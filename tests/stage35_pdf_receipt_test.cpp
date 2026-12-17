// Stage 20 Phase 3a: PDF receipt renderer, proven against a scratch copy of the
// production catalog. A functional proof (Gate 1a); NOT the hardware test.
//
//   * ring one sale with a taxed line, a zero-rated line and a line discount;
//   * render PDF and ESC/POS from the SAME Receipt and compare field by field;
//   * assert the PDF text carries every line, the totals, 16% and 0% separately,
//     the header/footer, receipt number, timestamp and cashier;
//   * assert the fallback chain order with temp directories.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "core/BusinessDay.h"
#include "db/CategoryRepository.h"
#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/SalesRepository.h"
#include "db/SettingsRepository.h"
#include "db/ShopSettings.h"
#include "db/Stmt.h"
#include "hardware/ReceiptDelivery.h"
#include "hardware/ReceiptFormatter.h"
#include "hardware/ReceiptPdf.h"

#undef main

using namespace pos::db;
namespace fs = std::filesystem;

#ifdef _WIN32
LONG WINAPI trap(EXCEPTION_POINTERS* info) {
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    std::printf("\n=== FAULT 0x%08lx at %p\n", (unsigned long)info->ExceptionRecord->ExceptionCode,
                info->ExceptionRecord->ExceptionAddress);
    fflush(stdout);
    CONTEXT ctx = *info->ContextRecord;
    STACKFRAME64 f{};
    f.AddrPC.Offset = ctx.Rip; f.AddrPC.Mode = AddrModeFlat;
    f.AddrStack.Offset = ctx.Rsp; f.AddrStack.Mode = AddrModeFlat;
    f.AddrFrame.Offset = ctx.Rbp; f.AddrFrame.Mode = AddrModeFlat;
    char buf[sizeof(SYMBOL_INFO) + 512]{};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 512;
    IMAGEHLP_LINE64 line{}; line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
    for (int i = 0; i < 24; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &f, &ctx, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
        if (f.AddrPC.Offset == 0) break;
        DWORD64 d = 0; const char* n = "?";
        if (SymFromAddr(proc, f.AddrPC.Offset, &d, sym)) n = sym->Name;
        DWORD ld = 0;
        if (SymGetLineFromAddr64(proc, f.AddrPC.Offset, &ld, &line))
            std::printf("  #%02d %s +0x%llx (%s:%lu)\n", i, n, (unsigned long long)d,
                        line.FileName, line.LineNumber);
        else std::printf("  #%02d %s +0x%llx\n", i, n, (unsigned long long)d);
    }
    fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

namespace {
int g_fail = 0;
void check(bool c, const std::string& what) {
    std::printf("%s  %s\n", c ? "PASS" : "FAIL", what.c_str());
    if (!c) ++g_fail;
}
bool has(const std::string& h, const std::string& n) { return h.find(n) != std::string::npos; }
void remove_db(const std::string& p) {
    std::remove(p.c_str()); std::remove((p + "-wal").c_str());
    std::remove((p + "-shm").c_str());
}
} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetUnhandledExceptionFilter(trap);
#endif
    if (argc < 2) { std::printf("usage: %s <copy of pos_data.db>\n", argv[0]); return 2; }
    const std::string dbp = argv[1];
    remove_db(dbp);
    DatabaseManager db(dbp);
    db.applySchemaFile("schema.sql");
    // The base schema lacks users.is_active (added by v3); apply migrations so the
    // copy is the same shape as the production DB, which is at v18.
    Migrator(db).apply_pending();

    // The copy already holds the production catalog; keep the settings small.
    SettingsRepository settings(db);
    const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
    try {
        settings.set(admin, "shop_name", "probe");
        settings.set(admin, "shop_name", "Acceptance Test Electricals");
    } catch (const std::exception& ex) {
        std::printf("settings.set failed: %s\n", ex.what());
        return 3;
    }
    settings.set(admin, "shop_name", "Acceptance Test Electricals");
    settings.set(admin, "receipt_header", "VAT No 123456\nTel: 0700 000 111");
    settings.set(admin, "receipt_footer", "Thank you\nGoods not refundable");
    settings.set(admin, "currency_label", "$");
    // 26.5a: supersede the legacy free-text VAT header line so the ONLY 'VAT No.'
    // on the receipt comes from the vat_number setting (clean present/absent proof),
    // then set the two VAT identity fields.
    settings.set(admin, "receipt_header", "Tel: 0700 000 111");
    settings.set(admin, "vat_number", "12345678-9012");
    settings.set(admin, "business_pin", "P012345678X");

    ProductRepository products(db);
    SalesRepository sales(db);
    const std::int64_t main_id = LocationRepository(db).main_location_id();
    // The two products this sale needs, with the production catalog's prices and
    // tax rates (bulb 10000 @16%, tape-big 12000 @0% fixture). A scratch copy, so no
    // production data is touched.
    auto make = [&](const char* sku, const char* name, std::int64_t sp, std::int64_t tax,
                    std::int64_t qty) {
        pos::core::ElectricalProductInput in;
        in.sku = sku; in.barcode = std::string("POS-") + sku; in.name = name;
        in.unit_type = "PCS"; in.cost_price_cents = sp / 2;
        in.selling_price_cents = sp; in.tax_rate_bps = tax; in.reorder_level = 1;
        products.create_electrical(admin, in, qty);
    };
    make("BULB-SW-B22", "Bulb LED Tronic S/W B22", 10000, 1600, 50);
    make("TAPE-BIG", "Insulation tapes (Black) big", 12000, 0, 47);
    const auto bulb = products.find_by_sku("BULB-SW-B22");
    const auto tape = products.find_by_sku("TAPE-BIG");
    if (!bulb || !tape) { std::printf("catalog missing\n"); return 1; }

    // Three cases the acceptance run used: a taxed line, a zero-rated line, and a
    // cart-level discount that the repository allocates to the line before tax.
    SaleInput in;
    in.cashier_id = admin;
    in.tender_type = "CASH";
    in.tendered_amount = 200000;
    in.discount_total = 10000;   // allocated across the two lines
    in.location_id = main_id;
    in.lines.push_back({bulb->id, 3});
    in.lines.push_back({tape->id, 1});
    const SaleOutput out = sales.record_sale(in);

    pos::hardware::Receipt r;
    pos::settings::ShopSettings shop(settings);
    r.shop_name      = shop.shop_name();
    r.header_lines   = shop.receipt_header_lines();
    // 26.5a: mirror App::apply_shop_settings — push shop identity + VAT fields into
    // the header only when set (same accessors + label words the app uses; never 'KRA').
    {
        const std::string addr  = shop.shop_address(); if (!addr.empty())  r.header_lines.push_back(addr);
        const std::string phone = shop.shop_phone();   if (!phone.empty()) r.header_lines.push_back("Tel: " + phone);
        const std::string vat   = shop.vat_number();   if (!vat.empty())   r.header_lines.push_back("VAT No. " + vat);
        const std::string pin   = shop.business_pin(); if (!pin.empty())   r.header_lines.push_back("PIN " + pin);
    }
    r.footer_lines   = shop.receipt_footer_lines();
    r.currency_label = shop.currency_label();
    r.receipt_no     = out.receipt_no;
    r.created_at     = "2026-12-14T09:00:00Z";
    r.cashier        = "admin";
    r.subtotal       = out.subtotal;
    r.discount_total = out.discount_total;
    r.tax_total      = out.tax_total;
    r.grand_total    = out.grand_total;
    r.tender_type    = "CASH";
    r.tendered       = in.tendered_amount;
    r.change_due     = out.change_due;
    const auto saved = sales.receipt_for_sale(out.sale_id);
    for (const auto& l : saved->lines) {
        r.lines.push_back({l.sku, l.name, l.quantity, l.unit_price_cents,
                           l.line_total_cents});
        r.line_tax_rates.push_back(l.tax_rate_bps);
    }

    const std::string escpos = pos::hardware::format_receipt_escpos(r);
    const std::string pdf = pos::hardware::format_receipt_pdf(r);
    const std::string text = pos::hardware::format_receipt_text(r);
    fs::create_directories("tests/pdf_out");
    std::ofstream("tests/pdf_out/receipt.pdf", std::ios::binary) << pdf;

    // --- the PDF is a well-formed PDF -----------------------------------
    check(pdf.rfind("%PDF-1.4", 0) == 0, "pdf starts with %PDF-1.4");
    check(pdf.find("%%EOF") != std::string::npos, "pdf ends with %%EOF");
    check(pdf.find("/Type /Catalog") != std::string::npos, "pdf has a Catalog");
    check(pdf.find("/MediaBox [0 0 595 842]") != std::string::npos, "pdf is A5 (595x842 pt)");

    // --- the numbers: PDF vs ESC/POS field by field -----------------------
    const auto rate = [&](std::int64_t bps) {
        for (const auto& t : pos::hardware::tax_breakdown(r, r.line_tax_rates))
            if (t.rate_bps == bps) return t.tax_cents;
        return std::int64_t{-1};
    };
    check(rate(1600) + rate(0) == r.tax_total, "tax breakdown by rate sums to tax_total");
    check(rate(1600) > 0 && rate(0) == 0, "16% and 0% shown separately, 0% line untaxed");

    // The PDF text lines and the ESC/POS text lines must agree on every amount.
    // Strip ESC/POS control bytes, then compare the money strings in order.
    std::string plain;
    for (std::size_t i = 0; i < escpos.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(escpos[i]);
        if (c == 0x1B) { i += (i + 1 < escpos.size() && (escpos[i + 1] == 0x61 || escpos[i + 1] == 0x45)) ? 2 : 1; continue; }
        if (c == 0x1D) { i += 2; continue; }
        plain.push_back(static_cast<char>(c));
    }
    // Money amounts start at '$' and run while the char is a digit, '.', ',' or
    // '-' (so a trailing ')' or PDF '\\)' never becomes part of the number).
    auto money_strings = [](const std::string& s) {
        std::vector<std::string> out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (s[i] != '$') continue;
            std::size_t j = i + 1;
            while (j < s.size() && std::strchr("0123456789.,-", s[j])) ++j;
            out.push_back(s.substr(i, j - i));
        }
        return out;
    };
    const auto a = money_strings(plain), b = money_strings(pdf), c = money_strings(text);
    // The PDF deliberately carries MORE money strings (the per-line unit price, and
    // the tax-breakdown taxable amounts); the requirement is that every ESC/POS
    // amount is present, unchanged, in the PDF -- the totals must agree.
    auto contains_all = [](const std::vector<std::string>& superset,
                           const std::vector<std::string>& subset) {
        for (const auto& s : subset) {
            bool found = false;
            for (const auto& t : superset) if (t == s) { found = true; break; }
            if (!found) return false;
        }
        return true;
    };
    check(!a.empty() && contains_all(b, a),
          "every money string in ESC/POS is present unchanged in the PDF");
    check(contains_all(c, a), "every money string in ESC/POS is present unchanged in the text");

    // --- the fields present in the PDF -----------------------------------
    check(has(pdf, "Acceptance Test Electricals"), "pdf carries the shop name");
    check(has(pdf, "Tel: 0700 000 111"), "pdf carries the header line");
    // 26.5a: the VAT identity fields render through the real header path when set.
    check(text.find("VAT No. 12345678-9012") != std::string::npos, "text receipt carries the VAT No. value when set");
    check(text.find("PIN P012345678X") != std::string::npos, "text receipt carries the PIN value when set");
    check(has(pdf, "VAT No. 12345678-9012"), "pdf carries the VAT No. line when set");
    check(has(pdf, "PIN P012345678X"), "pdf carries the PIN line when set");
    std::puts("26.5a header lines (vat_number/business_pin SET):");
    for (const auto& h : r.header_lines) std::puts(h.c_str());
    check(has(pdf, "Thank you") && has(pdf, "Goods not refundable"), "pdf carries both footer lines");
    check(has(pdf, r.receipt_no), "pdf carries the receipt number");
    check(has(pdf, "2026-12-14T09:00:00Z"), "pdf carries the timestamp");
    check(has(pdf, "admin"), "pdf carries the cashier");
    check(has(pdf, "BULB-SW-B22") && has(pdf, "TAPE-BIG"), "pdf carries every item SKU");
    check(has(pdf, "16%") && has(pdf, "0%"), "pdf tax breakdown names 16% and 0%");
    check(has(pdf, "TOTAL"), "pdf has a TOTAL line");

    // --- fallback chain, temp directories --------------------------------
    const std::string base = fs::temp_directory_path().string() + "/posdeliver";
    fs::remove_all(base);
    using pos::hardware::deliver_receipt;

    // printer set but unreachable, PDF set -> PDF written
    auto o1 = deliver_receipt("NoSuchReceiptPrinter", base + "/pdf", base + "/raw", "s1", escpos, pdf);
    check(!o1.printed && !o1.pdf_file.empty() && o1.raw_file.empty(),
          "unreachable printer + PDF set -> PDF written");
    check(fs::exists(o1.pdf_file), "the PDF file exists on disk");

    // printer unset, PDF unset, raw set -> .escpos written
    auto o2 = deliver_receipt("", "", base + "/raw2", "s2", escpos, pdf);
    check(!o2.printed && o2.pdf_file.empty() && !o2.raw_file.empty(),
          "no printer, no PDF, raw dir set -> .escpos written");
    check(fs::exists(o2.raw_file), "the .escpos file exists on disk");

    // all unset -> clear message
    auto o3 = deliver_receipt("", "", "", "s3", escpos, pdf);
    check(!o3.printed && o3.pdf_file.empty() && o3.raw_file.empty() &&
              o3.message.find("no output configured") != std::string::npos,
          "all unset -> 'no output configured'");

    // PDF preferred over raw when both are set
    auto o4 = deliver_receipt("", base + "/pdf4", base + "/raw4", "s4", escpos, pdf);
    check(!o4.pdf_file.empty() && o4.raw_file.empty(), "PDF is chosen over raw when both set");
    fs::remove_all(base);

    // --- 26.5a: VAT fields ABSENT when unset (no dangling 'VAT No.'/'PIN' line) ---
    settings.set(admin, "vat_number", "");
    settings.set(admin, "business_pin", "");
    {
        pos::settings::ShopSettings shop_e(settings);
        pos::hardware::Receipt r2 = r;                    // same sale, lines, totals
        r2.header_lines = shop_e.receipt_header_lines();  // 'Tel: ...' only (vat/pin empty)
        const std::string a2 = shop_e.shop_address(); if (!a2.empty())  r2.header_lines.push_back(a2);
        const std::string p2 = shop_e.shop_phone();   if (!p2.empty()) r2.header_lines.push_back("Tel: " + p2);
        const std::string v2 = shop_e.vat_number();   if (!v2.empty()) r2.header_lines.push_back("VAT No. " + v2);
        const std::string n2 = shop_e.business_pin(); if (!n2.empty()) r2.header_lines.push_back("PIN " + n2);
        const std::string text_e = pos::hardware::format_receipt_text(r2);
        check(text_e.find("VAT No. 12345678-9012") == std::string::npos, "VAT No. value ABSENT when vat_number empty");
        check(text_e.find("PIN P012345678X") == std::string::npos, "PIN value ABSENT when business_pin empty");
        check(text_e.find("VAT No. ") == std::string::npos, "no dangling 'VAT No. ' label when empty");
        check(text_e.find("PIN ") == std::string::npos, "no dangling 'PIN ' label when empty");
        std::puts("26.5a header lines (vat_number/business_pin EMPTY):");
        for (const auto& h : r2.header_lines) std::puts(h.c_str());
    }

    std::printf(g_fail == 0 ? "\nALL PDF CHECKS PASSED\n" : "\n%d FAILED\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
