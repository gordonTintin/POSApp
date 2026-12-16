#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pos::hardware {

struct ReceiptLine {
    std::string  sku;
    std::string  name;
    std::int64_t quantity        = 0;
    std::int64_t unit_price      = 0;   // minor units
    std::int64_t line_total      = 0;   // minor units
};

struct Receipt {
    // Shop identity and free-text header/footer, filled from ShopSettings by the
    // App. Empty header/footer vectors render nothing (not a blank line).
    std::string              shop_name;
    std::vector<std::string> header_lines;
    std::vector<std::string> footer_lines;
    std::string              currency_label;   // display only, e.g. "$"
    std::string  receipt_no;
    std::string  created_at;
    std::string  cashier;
    std::vector<ReceiptLine> lines;
    std::int64_t subtotal       = 0;
    std::int64_t discount_total = 0;
    std::int64_t tax_total      = 0;
    std::int64_t grand_total    = 0;
    std::string  tender_type;
    std::int64_t tendered       = 0;
    std::int64_t change_due     = 0;
    // Stage 20 Phase 3a: per-line tax rates, parallel to `lines`, used only for
    // the PDF tax breakdown. Empty means "all lines at 0%" for the breakdown.
    std::vector<std::int64_t> line_tax_rates;
};

// Stage 20 Phase 3a: tax grouped by rate, derived from the same line data the
// two text formatters use (line tax = line_total * rate / 10000, truncated, the
// rule in SalesRepository::record_sale). Sorted by rate ascending. The ESC/POS
// and text output above are unchanged by this; the PDF renderer consumes it.
struct TaxRateTotal {
    std::int64_t rate_bps    = 0;
    std::int64_t taxable      = 0;   // sum of line_total at this rate
    std::int64_t tax_cents    = 0;
};
// `line_tax_rates` is parallel to r.lines. If it is shorter, missing rates are 0.
std::vector<TaxRateTotal> tax_breakdown(const Receipt& r,
                                        const std::vector<std::int64_t>& line_tax_rates);

// Plain-text receipt (fallback + local receipt log).
std::string format_receipt_text(const Receipt& r);

// Raw ESC/POS byte stream for a physical printer (sent via the printer port).
// Kept minimal: init, bold on/off, text lines, line feeds, cut.
std::string format_receipt_escpos(const Receipt& r);

} // namespace pos::hardware
