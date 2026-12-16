#include "ReportsRepository.h"

#include "Stmt.h"
#include "core/Timestamps.h"

#include <fstream>
#include <stdexcept>

namespace pos::db {
namespace {

// Stage 20: every date predicate is a half-open UTC window [start, end) that
// comes from the business timezone. The bounds are bound parameters (?1, ?2), so
// the query stays sargable on the created_at / paid_at indexes and the business
// day is the shop's local midnight, not UTC midnight.
constexpr const char* kWindow =
    "created_at >= ?1 AND created_at < ?2";
constexpr const char* kWindowS =
    "s.created_at >= ?1 AND s.created_at < ?2";

// Validates an inclusive range: both dates well-formed and from <= to. An empty
// range is refused rather than reported as zero, so a typo in a date field cannot
// look like a quiet day.
void require_range(const std::string& from, const std::string& to) {
    if (!pos::core::is_iso_date(from) || !pos::core::is_iso_date(to))
        throw std::invalid_argument(
            "report: a range needs two valid YYYY-MM-DD dates (got '" + from + "' to '" +
            to + "')");
    if (from > to)
        throw std::invalid_argument("report: range start " + from + " is after end " + to);
}

} // namespace

// Stage 19c: one implementation. The single-day functions below call these with
// from == to, so a day and a range of one day are the same query.
DailySummary ReportsRepository::daily_summary_range(const std::string& from,
                                                    const std::string& to) {
    require_range(from, to);
    DailySummary s;
    Stmt q(db_,
        "SELECT COUNT(*), "
        "       COALESCE(SUM(subtotal_cents), 0), "
        "       COALESCE(SUM(discount_total_cents), 0), "
        "       COALESCE(SUM(tax_total_cents), 0), "
        "       COALESCE(SUM(grand_total_cents), 0) "
        "FROM sales "
        "WHERE status = 'COMPLETED' AND " + std::string(kWindow));
    const auto w = window_for_range(from, to);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    if (q.step()) {
        s.transaction_count = q.col_i64(0);
        s.subtotal_cents    = q.col_i64(1);
        s.discount_cents    = q.col_i64(2);
        s.tax_cents         = q.col_i64(3);
        s.gross_sales_cents = q.col_i64(4);
        s.avg_basket_cents  = s.transaction_count > 0
                                  ? s.gross_sales_cents / s.transaction_count
                                  : 0;
    }
    return s;
}

DailySummary ReportsRepository::daily_summary(const std::string& date_yyyy_mm_dd) {
    return daily_summary_range(date_yyyy_mm_dd, date_yyyy_mm_dd);
}

std::vector<TenderTotal> ReportsRepository::tender_breakdown_range(const std::string& from,
                                                                   const std::string& to) {
    require_range(from, to);
    std::vector<TenderTotal> out;
    Stmt q(db_,
        "SELECT tender_type, COUNT(*), COALESCE(SUM(grand_total_cents), 0) "
        "FROM sales "
        "WHERE status = 'COMPLETED' AND " + std::string(kWindow) + " "
        "GROUP BY tender_type ORDER BY tender_type");
    const auto w = window_for_range(from, to);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    while (q.step()) {
        out.push_back({q.col_text(0), q.col_i64(1), q.col_i64(2)});
    }
    return out;
}

std::vector<TenderTotal> ReportsRepository::tender_breakdown(const std::string& date_yyyy_mm_dd) {
    return tender_breakdown_range(date_yyyy_mm_dd, date_yyyy_mm_dd);
}

// Stage 20: the business timezone, read through the one ShopSettings accessor.
std::string ReportsRepository::business_timezone() {
    pos::settings::ShopSettings shop(settings_);
    return shop.business_timezone();
}

pos::core::UtcWindow ReportsRepository::window_for(const std::string& date_yyyy_mm_dd) {
    return pos::core::utc_window_for(date_yyyy_mm_dd, business_timezone());
}

pos::core::UtcWindow ReportsRepository::window_for_range(const std::string& from,
                                                         const std::string& to) {
    return pos::core::utc_window_for_range(from, to, business_timezone());
}

std::vector<LowStockItem> ReportsRepository::low_stock(std::int64_t default_threshold) {
    std::vector<LowStockItem> out;
    if (default_threshold < 0) default_threshold = 0;
    // Precedence: the product's own reorder_level when set (> 0), otherwise the
    // global default (low_stock_threshold). The applied threshold is returned so
    // the UI shows what was actually compared against.
    Stmt q(db_,
        "SELECT p.sku, p.name, "
        "       CASE WHEN p.reorder_level > 0 THEN p.reorder_level ELSE ?2 END, "
        "       b.quantity_on_hand "
        // Only the sale location: one balance row per product per location, so
        // a second location must not produce a duplicate low-stock row.
        "FROM products p JOIN inventory_balances b ON b.product_id = p.id "
        "     AND b.location_id = (SELECT id FROM locations WHERE name = 'Main') "
        "WHERE p.is_active = 1 AND "
        "      b.quantity_on_hand <= "
        "          (CASE WHEN p.reorder_level > 0 THEN p.reorder_level ELSE ?2 END) "
        "ORDER BY (b.quantity_on_hand - "
        "          (CASE WHEN p.reorder_level > 0 THEN p.reorder_level ELSE ?2 END)) ASC");
    q.bind(2, default_threshold);
    while (q.step()) {
        out.push_back({q.col_text(0), q.col_text(1), q.col_i64(2), q.col_i64(3)});
    }
    return out;
}

std::vector<ReportsRepository::CashierTotals> ReportsRepository::per_cashier_range(
    const std::string& from, const std::string& to) {
    require_range(from, to);
    // Attribution by sales.created_at (when the sale was rung), the same key the
    // single-day report uses. A void does not change created_at, so a sale voided
    // later stays on the day it was rung; voiding also removes the sale's payment
    // rows, so its net is 0 with no special handling.
    std::vector<CashierTotals> out;
    // Sales totals per cashier (gross = grand_total of COMPLETED sales).
    Stmt q(db_,
        "SELECT s.cashier_id, COALESCE(u.username,''), COUNT(*), "
        "       COALESCE(SUM(s.grand_total_cents), 0) "
        "FROM sales s LEFT JOIN users u ON u.id = s.cashier_id "
        "WHERE s.status = 'COMPLETED' AND " + std::string(kWindowS) + " "
        "GROUP BY s.cashier_id ORDER BY s.cashier_id");
    const auto w = window_for_range(from, to);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    while (q.step()) {
        CashierTotals c;
        c.cashier_id        = q.col_i64(0);
        c.cashier_username  = q.col_text(1);
        c.transaction_count = q.col_i64(2);
        c.gross_cents       = q.col_i64(3);
        out.push_back(c);
    }

    // Reversals attributed to the sale's cashier: a PAYMENT reversal points at a
    // payments row whose reference is a sale, and the sale carries the cashier.
    // The reversal date filter is the same one day_receipts_range uses (the
    // reversal's own created_at, within the range) -- so the per-cashier net sums
    // to day_receipts_range net for the same range.
    Stmt rq(db_,
        "SELECT s.cashier_id, COALESCE(SUM(r.amount_cents), 0) "
        "FROM reversals r "
        "JOIN payments p ON p.id = r.entity_id "
        "JOIN sales s    ON s.id = p.reference_id "
        "WHERE r.entity_type = 'PAYMENT' AND r.created_at >= ?1 AND r.created_at < ?2 "
        "GROUP BY s.cashier_id");
    rq.bind(1, w.start_iso);
    rq.bind(2, w.end_iso);
    std::vector<std::pair<std::int64_t, std::int64_t>> rev_by_cashier;
    while (rq.step())
        rev_by_cashier.push_back({rq.col_i64(0), rq.col_i64(1)});

    for (auto& c : out) {
        c.reversal_cents = 0;
        for (const auto& rc : rev_by_cashier)
            if (rc.first == c.cashier_id) c.reversal_cents = rc.second;
        c.net_cents = c.gross_cents - c.reversal_cents;
    }
    return out;
}

std::vector<TopItem> ReportsRepository::top_items(const std::string& date_yyyy_mm_dd, int limit) {
    std::vector<TopItem> out;
    if (limit <= 0) limit = 5;
    Stmt q(db_,
        "SELECT p.sku, p.name, COALESCE(SUM(si.quantity), 0), "
        "       COALESCE(SUM(si.line_total_cents), 0) "
        "FROM sale_items si "
        "JOIN sales s ON s.id = si.sale_id "
        "JOIN products p ON p.id = si.product_id "
        "WHERE s.status = 'COMPLETED' AND s.created_at >= ?1 AND s.created_at < ?2 "
        "GROUP BY si.product_id "
        "ORDER BY SUM(si.quantity) DESC LIMIT ?3");
    const auto w = window_for(date_yyyy_mm_dd);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    q.bind(3, limit);
    while (q.step()) {
        out.push_back({q.col_text(0), q.col_text(1), q.col_i64(2), q.col_i64(3)});
    }
    return out;
}

ProfitSummary ReportsRepository::profit_summary_range(const std::string& from,
                                                      const std::string& to) {
    require_range(from, to);
    ProfitSummary p;
    // Revenue and tax at line level; COGS from the unit cost stored on each
    // sale item, so a later purchase-price change never rewrites history.
    Stmt q(db_,
        "SELECT COALESCE(SUM(si.line_total_cents), 0), "
        "       COALESCE(SUM((si.line_total_cents * si.tax_rate_bps) / 10000), 0), "
        "       COALESCE(SUM(si.unit_cost_cents * si.quantity), 0) "
        "FROM sale_items si JOIN sales s ON s.id = si.sale_id "
        "WHERE s.status = 'COMPLETED' AND " + std::string(kWindowS));
    const auto w = window_for_range(from, to);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    if (q.step()) {
        p.revenue_net_cents = q.col_i64(0);
        p.tax_cents         = q.col_i64(1);
        p.cost_cents        = q.col_i64(2);
        p.gross_profit_cents = p.revenue_net_cents - p.cost_cents;
    }
    return p;
}

ProfitSummary ReportsRepository::profit_summary(const std::string& date_yyyy_mm_dd) {
    return profit_summary_range(date_yyyy_mm_dd, date_yyyy_mm_dd);
}

StockValuation ReportsRepository::stock_valuation() {
    StockValuation v;
    Stmt q(db_,
        "SELECT COALESCE(SUM(b.quantity_on_hand), 0), "
        "       COALESCE(SUM(b.quantity_on_hand * p.cost_price_cents), 0), "
        "       COUNT(*) "
        "FROM products p JOIN inventory_balances b ON b.product_id = p.id "
        "WHERE p.is_active = 1");
    if (q.step()) {
        v.units          = q.col_i64(0);
        v.cost_cents     = q.col_i64(1);
        v.product_count  = q.col_i64(2);
    }
    return v;
}

bool ReportsRepository::export_daily_csv(const std::string& date_yyyy_mm_dd,
                                         const std::string& path, std::string* error) {
    const DailySummary s  = daily_summary(date_yyyy_mm_dd);
    const DayReceipts  r  = day_receipts(date_yyyy_mm_dd);
    const ProfitSummary p = profit_summary(date_yyyy_mm_dd);

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        if (error) *error = "cannot open " + path + " for writing";
        return false;
    }
    f << "date,metric,value_cents\n";
    f << date_yyyy_mm_dd << ",transactions," << s.transaction_count << "\n";
    f << date_yyyy_mm_dd << ",subtotal_cents," << s.subtotal_cents << "\n";
    f << date_yyyy_mm_dd << ",discount_cents," << s.discount_cents << "\n";
    f << date_yyyy_mm_dd << ",tax_cents," << s.tax_cents << "\n";
    f << date_yyyy_mm_dd << ",gross_sales_cents," << s.gross_sales_cents << "\n";
    f << date_yyyy_mm_dd << ",avg_basket_cents," << s.avg_basket_cents << "\n";
    f << date_yyyy_mm_dd << ",gross_receipts_cents," << r.gross_cents << "\n";
    f << date_yyyy_mm_dd << ",reversals_cents," << r.reversal_cents << "\n";
    f << date_yyyy_mm_dd << ",net_receipts_cents," << r.net_cents << "\n";
    f << date_yyyy_mm_dd << ",standalone_receipts_cents," << r.standalone_cents << "\n";
    {
        // Stage 16: sales charged to a customer account (not cash).
        const CreditSalesSummary credit = credit_sales_summary(date_yyyy_mm_dd);
        f << date_yyyy_mm_dd << ",on_account_sale_count," << credit.sale_count << "\n";
        f << date_yyyy_mm_dd << ",on_account_cents," << credit.total_cents << "\n";
    }
    f << date_yyyy_mm_dd << ",revenue_net_cents," << p.revenue_net_cents << "\n";
    f << date_yyyy_mm_dd << ",cost_cents," << p.cost_cents << "\n";
    f << date_yyyy_mm_dd << ",gross_profit_cents," << p.gross_profit_cents << "\n";
    if (!f) {
        if (error) *error = "write failed for " + path;
        return false;
    }
    return true;
}

DayReceipts ReportsRepository::day_receipts(const std::string& date_yyyy_mm_dd) {
    return day_receipts_range(date_yyyy_mm_dd, date_yyyy_mm_dd);
}

DayReceipts ReportsRepository::day_receipts_range(const std::string& from,
                                                  const std::string& to) {
    require_range(from, to);
    DayReceipts r;
    // One statement over the payments ledger for the UTC day. `INBOUND_CUSTOMER`
    // covers both sale-driven rows (linked to a real, COMPLETED sale) and
    // standalone customer collections recorded independently. Voided sales net
    // out at the source: void_sale deletes the sale's payment row(s), and the
    // status check below means a residual row pointing at a VOIDED sale is
    // excluded instead of being counted as a standalone inbound payment.
    //
    // "Sale-driven" = the row is of kind SALE AND references a sale that still
    // exists with status 'COMPLETED'; everything else inbound is "standalone".
    // This is what makes a register reconcile tender against cash. paid_at — the
    // money date, the same column payments.list() uses — is the day filter, not
    // created_at.
    Stmt q(db_,
        "SELECT COALESCE(SUM(CASE WHEN p.reference_type='SALE' AND s.id IS NOT NULL "
        "                           AND s.status = 'COMPLETED' "
        "                           THEN p.amount_cents ELSE 0 END), 0), "
        "       COALESCE(SUM(CASE WHEN p.reference_type='SALE' AND s.id IS NOT NULL "
        "                           AND s.status = 'COMPLETED' "
        "                           THEN 0 "
        "                          WHEN p.reference_type='SALE' AND s.id IS NOT NULL "
        "                           THEN 0 ELSE p.amount_cents END), 0) "
        "FROM payments p "
        "LEFT JOIN sales s ON s.id = p.reference_id "
        "WHERE p.direction = 'INBOUND_CUSTOMER' AND p.paid_at >= ?1 AND p.paid_at < ?2");
    const auto w = window_for_range(from, to);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    if (q.step()) {
        r.sale_driven_cents = q.col_i64(0);
        r.standalone_cents  = q.col_i64(1);
        r.gross_cents       = r.sale_driven_cents + r.standalone_cents;
    }

    // Reversals of the day are netted out of the cash figure; they are reported
    // as a positive amount so the Dashboard can label "Reversals" and subtract
    // it, never show a negative number. Only PAYMENT reversals affect cash;
    // CUSTOMER_PAYMENT rows are credit payments recorded separately.
    // Reversed CUSTOMER_PAYMENT cash is netted out as well: that money was
    // refunded, so the day's cash total must not keep counting it. Only
    // reversals dated on the original payment's day are considered.
    r.reversal_cents = reversals_.reversed_total_in_range(reversal::kPayment, from, to) +
                       reversals_.reversed_customer_cash_by_payment_date_in_range(from, to);
    r.net_cents      = r.gross_cents - r.reversal_cents;
    return r;
}

CreditSalesSummary ReportsRepository::credit_sales_summary(const std::string& date_yyyy_mm_dd) {
    CreditSalesSummary s;
    Stmt q(db_,
        "SELECT COUNT(*), COALESCE(SUM(grand_total_cents), 0) FROM sales "
        "WHERE status = 'COMPLETED' AND credit_customer_id IS NOT NULL AND " +
        std::string(kWindow));
    const auto w = window_for(date_yyyy_mm_dd);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    if (q.step()) {
        s.sale_count  = q.col_i64(0);
        s.total_cents = q.col_i64(1);
    }
    return s;
}

} // namespace pos::db
