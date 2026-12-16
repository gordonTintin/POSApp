#pragma once

#include "DatabaseManager.h"
#include "ReversalRepository.h"
#include "SettingsRepository.h"
#include "ShopSettings.h"
#include "core/BusinessDay.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pos::db {

struct DailySummary {
    std::int64_t transaction_count = 0;
    std::int64_t subtotal_cents    = 0;
    std::int64_t discount_cents    = 0;
    std::int64_t tax_cents         = 0;
    std::int64_t gross_sales_cents = 0;
    std::int64_t avg_basket_cents  = 0;
};

struct TenderTotal {
    std::string  tender_type;
    std::int64_t count       = 0;
    std::int64_t total_cents = 0;
};

struct LowStockItem {
    std::string  sku;
    std::string  name;
    std::int64_t reorder_level    = 0;
    std::int64_t quantity_on_hand = 0;
};

struct TopItem {
    std::string  sku;
    std::string  name;
    std::int64_t units   = 0;
    std::int64_t revenue = 0;
};

// Money actually taken in during one UTC day, from the payments ledger.
//
// `net` is the number the day sheet should report: every INBOUND_CUSTOMER
// payment that still exists. A voided sale's payment row is deleted by
// SalesRepository::void_sale, so voided sales net out to zero with no special
// handling; a residual row that still points at a VOIDED sale is also treated
// as excluded (never as a standalone collection). Standalone (unlinked)
// customer payments are included.
// `sale_driven` (reference_type='SALE' on a COMPLETED sale) and `standalone`
// (everything else inbound) are split out so a register can reconcile tender
// against cash.
struct DayReceipts {
    std::int64_t sale_driven_cents = 0;   // payments tied to a COMPLETED sale
    std::int64_t standalone_cents  = 0;   // other INBOUND_CUSTOMER payments
    std::int64_t gross_cents       = 0;   // sale_driven + standalone
    std::int64_t reversal_cents    = 0;   // PAYMENT reversals created that day (positive)
    std::int64_t net_cents         = 0;   // gross - reversals (the cash figure)
};

// Sales profitability for one UTC day. `cost_cents` is the COGS of the units
// sold (unit_cost_cents * quantity at the time of sale) and `gross_profit_cents`
// is revenue net of tax minus cost. Money is integer cents throughout.
struct ProfitSummary {
    std::int64_t revenue_net_cents = 0;   // SUM(subtotal - discount)
    std::int64_t tax_cents         = 0;
    std::int64_t cost_cents        = 0;
    std::int64_t gross_profit_cents = 0;
};

// Stock on hand valued at cost (quantity_on_hand * cost_price_cents).
struct StockValuation {
    std::int64_t units      = 0;
    std::int64_t cost_cents = 0;
    std::int64_t product_count = 0;
};

// Sales put on a customer's account for one UTC day.
struct CreditSalesSummary {
    std::int64_t sale_count  = 0;
    std::int64_t total_cents = 0;
};

// Read-only reporting queries. Safe to call from the UI thread; each query is
// a single statement (SQLite gives it a consistent snapshot).
class ReportsRepository {
public:
    explicit ReportsRepository(DatabaseManager& db)
        : db_(db), reversals_(db), settings_(db) {}

    // date_yyyy_mm_dd compares against date(created_at) in UTC.
    DailySummary daily_summary(const std::string& date_yyyy_mm_dd);

    // ---- Stage 19c: inclusive range variants --------------------------------
    // `from` and `to` are inclusive YYYY-MM-DD bounds over the same UTC
    // created_at / paid_at keys the single-day functions use. The predicate is
    // `ts >= from AND ts < to + 1 day`, so every day in the range is included and
    // the next day is not. An empty date or from > to throws std::invalid_argument
    // rather than returning an empty result. Each range function returns exactly
    // the sum of the single-day functions over the range; the tests assert it.
    DailySummary daily_summary_range(const std::string& from, const std::string& to);
    std::vector<TenderTotal> tender_breakdown_range(const std::string& from,
                                                    const std::string& to);
    DayReceipts day_receipts_range(const std::string& from, const std::string& to);
    ProfitSummary profit_summary_range(const std::string& from, const std::string& to);

    // Stage 19c: one cashier's sales over an inclusive range. A sale is
    // attributed by sales.created_at (when it was rung), not by a later void
    // timestamp, so voiding a sale does not move it to another day.
    struct CashierTotals {
        std::int64_t cashier_id       = 0;
        std::string  cashier_username;
        std::int64_t transaction_count = 0;
        std::int64_t gross_cents      = 0;
        std::int64_t reversal_cents   = 0;
        std::int64_t net_cents        = 0;
    };
    std::vector<CashierTotals> per_cashier_range(const std::string& from,
                                                 const std::string& to);
    std::vector<TenderTotal> tender_breakdown(const std::string& date_yyyy_mm_dd);
    // Low stock for the Main location. A product's own reorder_level wins when it
    // is > 0; a product with reorder_level = 0 (meaning "not set") falls back to
    // `default_threshold`, which the caller reads once from
    // ShopSettings::low_stock_threshold(). The row reports the threshold that was
    // actually applied.
    std::vector<LowStockItem> low_stock(std::int64_t default_threshold);
    std::vector<TopItem> top_items(const std::string& date_yyyy_mm_dd, int limit = 5);

    // Net customer receipts for the day from the payments ledger (see
    // DayReceipts). Voided sales contribute nothing because their payment row
    // is removed on void; standalone inbound rows are included.
    DayReceipts day_receipts(const std::string& date_yyyy_mm_dd);

    // Stage 16: sales charged to a customer account on one UTC day. A credit
    // sale has sales.credit_customer_id set and wrote no payments row, so it is
    // deliberately NOT part of day_receipts() (cash); it is reported separately.
    CreditSalesSummary credit_sales_summary(const std::string& date_yyyy_mm_dd);

    // Stage 12: profit, net after expenses and stock valuation.
    ProfitSummary profit_summary(const std::string& date_yyyy_mm_dd);
    StockValuation stock_valuation();

    // Writes a UTF-8 CSV report for the day to `path`. Returns false when the
    // file cannot be written. Columns: metric,value_cents (one row per metric).
    bool export_daily_csv(const std::string& date_yyyy_mm_dd, const std::string& path,
                          std::string* error);

private:
    DatabaseManager& db_;
    ReversalRepository reversals_;   // day_receipts() nets PAYMENT reversals
    pos::db::SettingsRepository settings_;

    // Stage 20: the business timezone, read once per call through the one
    // ShopSettings accessor (the 18a single-read rule). "": machine local.
    std::string business_timezone();
    // The UTC window for a business date (or inclusive range) in that timezone.
    // Every date predicate filters on this window, so a local midnight boundary
    // is honoured and a range can never disagree with the sum of its days.
    pos::core::UtcWindow window_for(const std::string& date_yyyy_mm_dd);
    pos::core::UtcWindow window_for_range(const std::string& from, const std::string& to);
};

} // namespace pos::db
