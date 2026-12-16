#include "ReceiptFormatter.h"
#include "../core/Currency.h"

#include <limits>
#include <map>
#include <sstream>

namespace pos::hardware {

// Money is formatted with the label the caller passed (ShopSettings::
// currency_label()); the arithmetic stays integer minor units.
static std::string money(std::int64_t minor, const std::string& label) {
    return pos::core::format_money(minor, label);
}

// Fixed-width "left .... right" row. All width arithmetic is signed and
// clamped so a long left/right string can never underflow the size_t used by
// std::string's fill constructor.
// Negation that is safe for INT64_MIN (plain `-x` would be UB).
static std::int64_t negate_safely(std::int64_t v) {
    if (v == std::numeric_limits<std::int64_t>::min()) return v;
    return -v;
}

static std::string row(const std::string& left, const std::string& right, int width = 32) {
    if (width < 1) width = 1;

    std::string r = right;
    if (static_cast<int>(r.size()) > width)
        r = r.substr(0, static_cast<std::size_t>(width));

    int avail = width - static_cast<int>(r.size());
    std::string l = left.substr(0, static_cast<std::size_t>(avail));

    int pad = width - static_cast<int>(l.size()) - static_cast<int>(r.size());
    if (pad < 0) pad = 0;

    return l + std::string(static_cast<std::size_t>(pad), ' ') + r;
}

// Stage 20 Phase 3a: group the same line totals by tax rate. The per-line tax is
// computed with the exact rule record_sale used, so the PDF breakdown cannot
// disagree with the totals: sum(tax_cents) == r.tax_total when the rates passed
// are the sale's rates.
std::vector<TaxRateTotal> tax_breakdown(const Receipt& r,
                                        const std::vector<std::int64_t>& line_tax_rates) {
    std::map<std::int64_t, TaxRateTotal> by_rate;
    for (std::size_t i = 0; i < r.lines.size(); ++i) {
        const std::int64_t rate = i < line_tax_rates.size() ? line_tax_rates[i] : 0;
        TaxRateTotal& t = by_rate[rate];
        t.rate_bps   = rate;
        t.taxable   += r.lines[i].line_total;
        t.tax_cents += (r.lines[i].line_total * rate) / 10000;
    }
    std::vector<TaxRateTotal> out;
    out.reserve(by_rate.size());
    for (const auto& kv : by_rate) out.push_back(kv.second);
    return out;
}

std::string format_receipt_text(const Receipt& r) {
    const std::string& label = r.currency_label;
    std::ostringstream os;
    // Shop name is the first line; an empty name is impossible (ShopSettings
    // falls back to the shipped default), but guard anyway with a neutral rule.
    os << "========== " << (r.shop_name.empty() ? "POS RECEIPT" : r.shop_name) << " ==========\n";
    // Free-text header: one line per entry, none when the vector is empty.
    for (const auto& line : r.header_lines) os << line << "\n";
    if (!r.header_lines.empty()) os << "--------------------------------\n";
    os << row("Receipt:", r.receipt_no) << "\n";
    os << row("Date:", r.created_at) << "\n";
    os << row("Cashier:", r.cashier) << "\n";
    os << "--------------------------------\n";
    for (const auto& l : r.lines) {
        os << l.name << "  x" << l.quantity << "\n";
        os << row("  " + l.sku, money(l.line_total, label)) << "\n";
    }
    os << "--------------------------------\n";
    os << row("Subtotal", money(r.subtotal, label)) << "\n";
    os << row("Discount", money(negate_safely(r.discount_total), label)) << "\n";
    os << row("Tax", money(r.tax_total, label)) << "\n";
    os << row("TOTAL", money(r.grand_total, label)) << "\n";
    os << row("Tender (" + r.tender_type + ")", money(r.tendered, label)) << "\n";
    os << row("Change", money(r.change_due, label)) << "\n";
    for (const auto& line : r.footer_lines) os << line << "\n";
    os << "=================================\n";
    return os.str();
}

std::string format_receipt_escpos(const Receipt& r) {
    const std::string& label = r.currency_label;
    std::string out;
    out += "\x1B\x40";                 // init
    out += "\x1B\x61\x01";             // center
    out += "\x1B\x45\x01";             // bold on
    out += (r.shop_name.empty() ? std::string("ELECTRICAL STORE") : r.shop_name) + "\n";
    out += "\x1B\x45\x00";             // bold off
    // Free-text header, still centred (the caller's text as authored).
    for (const auto& line : r.header_lines) out += line + "\n";
    out += "Receipt: " + r.receipt_no + "\n";
    out += "Date: " + r.created_at + "\n";
    out += "Cashier: " + r.cashier + "\n";
    out += "\x1B\x61\x00";             // left
    for (const auto& l : r.lines) {
        out += l.name + " x" + std::to_string(l.quantity) + "\n";
        out += "  " + l.sku + "  " + money(l.line_total, label) + "\n";
    }
    out += "--------------------------------\n";
    out += "Subtotal  " + money(r.subtotal, label) + "\n";
    out += "Discount  " + money(negate_safely(r.discount_total), label) + "\n";
    out += "Tax       " + money(r.tax_total, label) + "\n";
    out += "\x1B\x45\x01TOTAL     " + money(r.grand_total, label) + "\x1B\x45\x00\n";
    out += "Tender    " + money(r.tendered, label) + " (" + r.tender_type + ")\n";
    out += "Change    " + money(r.change_due, label) + "\n";
    for (const auto& line : r.footer_lines) out += line + "\n";
    out += "\n\n\n\x1D\x56\x00";       // feed + full cut
    return out;
}

} // namespace pos::hardware
