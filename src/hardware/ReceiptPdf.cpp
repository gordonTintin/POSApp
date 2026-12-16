#include "ReceiptPdf.h"

#include "../core/Currency.h"

#include <cstdio>
#include <string>
#include <vector>

namespace pos::hardware {
namespace {

// PDF text strings escape ( ) and \ and keep 7-bit ASCII. A non-ASCII byte (a
// currency label can be any UTF-8 string) is replaced with '?' rather than
// emitting a broken PDF: the receipt is recorded in the text/ESC/POS outputs, and
// the PDF is the readable proof.
std::string pdf_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c >= 128) { out += '?'; continue; }
        if (c == '(' || c == ')' || c == '\\') out += '\\';
        out += static_cast<char>(c);
    }
    return out;
}

std::string money(const std::int64_t minor, const std::string& label) {
    return pos::core::format_money(minor, label);
}

// Right-pad / left-pad a line to the 32-column width the receipt layout uses,
// so the PDF and the paper receipt read the same.
std::string row(const std::string& left, const std::string& right) {
    constexpr std::size_t width = 32;
    std::string r = right;
    if (r.size() > width) r = r.substr(0, width);
    std::string l = left;
    if (l.size() > width - r.size()) l = l.substr(0, width - r.size());
    return l + std::string(width - l.size() - r.size(), ' ') + r;
}

struct Page {
    std::vector<std::string> lines;
};

// Build the receipt as text lines: the same content and order as
// format_receipt_text, plus the tax breakdown by rate (PDF-only, additive).
std::vector<std::string> receipt_lines(const Receipt& r) {
    std::vector<std::string> out;
    const std::string& label = r.currency_label;
    out.push_back((r.shop_name.empty() ? "POS RECEIPT" : r.shop_name));
    for (const auto& h : r.header_lines) out.push_back(h);
    out.push_back("");
    out.push_back(row("Receipt:", r.receipt_no));
    out.push_back(row("Date:", r.created_at));
    out.push_back(row("Cashier:", r.cashier));
    out.push_back("--------------------------------");
    for (const auto& l : r.lines) {
        out.push_back(l.name + "  x" + std::to_string(l.quantity));
        out.push_back(row("  " + l.sku + "  " + money(l.unit_price, label),
                          money(l.line_total, label)));
    }
    out.push_back("--------------------------------");
    out.push_back(row("Subtotal", money(r.subtotal, label)));
    out.push_back(row("Discount", money(-r.discount_total, label)));

    // Tax breakdown by rate, from the same line data (additive; not on paper).
    const auto rates = tax_breakdown(r, r.line_tax_rates);
    if (!rates.empty()) {
        out.push_back("Tax by rate:");
        for (const auto& t : rates) {
            char pct[16];
            std::snprintf(pct, sizeof pct, "%lld%%",
                          static_cast<long long>(t.rate_bps / 100));
            out.push_back(row("  " + std::string(pct) + " on " + money(t.taxable, label),
                              money(t.tax_cents, label)));
        }
    }
    out.push_back(row("TOTAL", money(r.grand_total, label)));
    out.push_back(row("Tender (" + r.tender_type + ")", money(r.tendered, label)));
    out.push_back(row("Change", money(r.change_due, label)));
    for (const auto& f : r.footer_lines) out.push_back(f);
    return out;
}

std::vector<Page> paginate(const std::vector<std::string>& lines) {
    // 9 pt text, 13 pt leading, 40 pt top margin, 40 pt bottom margin.
    constexpr float leading = 13.0f;
    constexpr float top = 40.0f;
    constexpr float usable = kPdfPageHeightPt - top - 40.0f;
    const int per_page = static_cast<int>(usable / leading);
    std::vector<Page> pages;
    for (std::size_t i = 0; i < lines.size(); i += static_cast<std::size_t>(per_page)) {
        Page p;
        const std::size_t end = std::min(lines.size(), i + static_cast<std::size_t>(per_page));
        for (std::size_t k = i; k < end; ++k) p.lines.push_back(lines[k]);
        pages.push_back(std::move(p));
    }
    if (pages.empty()) pages.push_back(Page{});
    return pages;
}

std::string stream_for(const Page& p) {
    std::string s;
    s += "BT\n/F1 9 Tf\n12 TL\n";
    float y = kPdfPageHeightPt - 40.0f;
    s += "40 " + std::to_string(static_cast<int>(y)) + " Td\n";
    for (const auto& line : p.lines) {
        s += "(" + pdf_escape(line) + ") Tj\nT*\n";
    }
    s += "ET\n";
    return s;
}

} // namespace

std::string format_receipt_pdf(const Receipt& r) {
    const auto pages = paginate(receipt_lines(r));

    // Object layout: 1 Catalog, 2 Pages, 3 Font, then per page: content + page.
    // (3 + 2*n + 1) objects total.
    const int n = static_cast<int>(pages.size());
    const int first_page_obj = 4;               // page object ids start here
    const int first_content_obj = first_page_obj + n;
    const int total_objects = 3 + 2 * n;

    std::vector<std::string> objects(total_objects + 1);   // 1-based

    objects[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    {
        std::string kids = "[";
        for (int i = 0; i < n; ++i) kids += " " + std::to_string(first_page_obj + i) + " 0 R";
        kids += " ]";
        const float w = kPdfPageWidthPt, h = kPdfPageHeightPt;
        objects[2] = "<< /Type /Pages /Kids " + kids + " /Count " + std::to_string(n) + " >>";
        objects[3] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
                     "/Encoding /WinAnsiEncoding >>";
        (void)w; (void)h;
    }
    for (int i = 0; i < n; ++i) {
        const int page_obj = first_page_obj + i;
        const int content_obj = first_content_obj + i;
        const std::string content = stream_for(pages[i]);
        objects[page_obj] =
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " +
            std::to_string(static_cast<int>(kPdfPageWidthPt)) + " " +
            std::to_string(static_cast<int>(kPdfPageHeightPt)) +
            "] /Resources << /Font << /F1 3 0 R >> >> /Contents " +
            std::to_string(content_obj) + " 0 R >>";
        objects[content_obj] = "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" +
                               content + "endstream";
    }

    std::string pdf = "%PDF-1.4\n";
    std::vector<std::size_t> offsets(total_objects + 1, 0);
    for (int i = 1; i <= total_objects; ++i) {
        offsets[i] = pdf.size();
        pdf += std::to_string(i) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const std::size_t xref = pdf.size();
    pdf += "xref\n0 " + std::to_string(total_objects + 1) + "\n";
    pdf += "0000000000 65535 f \n";
    for (int i = 1; i <= total_objects; ++i) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%010zu 00000 n \n", offsets[i]);
        pdf += buf;
    }
    pdf += "trailer\n<< /Size " + std::to_string(total_objects + 1) + " /Root 1 0 R >>\n";
    pdf += "startxref\n" + std::to_string(xref) + "\n%%EOF\n";
    return pdf;
}

} // namespace pos::hardware
