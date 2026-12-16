// Stage 12 verification: profit, stock valuation and CSV export.
//
//   * profit_summary() nets tax out of revenue and uses the unit cost stored on
//     each sale item (history is not rewritten by later price changes).
//   * stock_valuation() sums whole units at cost.
//   * export_daily_csv() writes one row per metric and fails cleanly when the
//     path is not writable.
//
// Run from the repository root:
//   out\build\x64-debug\stage10_reports_test.exe
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "core/BusinessDay.h"
#include "core/Sha256.h"
#include "core/Timestamps.h"
#include "db/SettingsRepository.h"
#include "db/ShopSettings.h"
#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/ReportsRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"

using namespace pos::db;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace

int main() {
    try {
        std::printf("\n-- profit, valuation and CSV export --\n");
        const std::string db_path = "tests/stage10_reports.db";
        const std::string csv_path = "tests/stage10_report.csv";
        remove_db(db_path);
        std::remove(csv_path.c_str());

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        ProductRepository products(db);
        SalesRepository sales(db);
        ReportsRepository reports(db);

        pos::core::ElectricalProductInput p;
        p.sku = "LMP-1";
        p.name = "LED lamp";
        p.cost_price_cents = 400;
        p.selling_price_cents = 1000;
        p.tax_rate_bps = 1500;   // 15%
        const std::int64_t pid = products.create_electrical(admin, p, 40);

        // Two units: line total 2000, tax 300, cost 800.
        SaleInput in;
        in.cashier_id = admin;
        in.tender_type = "CASH";
        in.tendered_amount = 3000;
        in.location_id     = LocationRepository(db).main_location_id();
        in.lines.push_back({pid, 2, 0, 0});
        const SaleOutput out = sales.record_sale(in);
        check(out.tax_total == 300, "fixture: tax is 300");

        // A later cost change must not rewrite the sale's profit.
        pos::core::ElectricalProductInput edit = p;
        edit.cost_price_cents = 900;
        edit.selling_price_cents = 1000;
        edit.tax_rate_bps = 1500;
        products.update_electrical(admin, pid, edit);

        // Stage 21 close-out (Bucket A): profit_summary() resolves the BUSINESS day
        // (configured timezone, machine local by default), not the UTC calendar
        // date — between 00:00 and 03:00 EAT iso_today() is the previous UTC date.
        const std::string biz_today = pos::core::today_business_date(
            pos::settings::ShopSettings(SettingsRepository(db)).business_timezone());
        const ProfitSummary pr = reports.profit_summary(biz_today);
        check(pr.revenue_net_cents == 2000, "revenue is net of tax (2000)");
        check(pr.tax_cents == 300, "profit summary reports the tax (300)");
        check(pr.cost_cents == 800, "COGS uses the sale-time unit cost (400 x 2)");
        check(pr.gross_profit_cents == 1200, "gross profit = 2000 - 800");
        check(reports.profit_summary("2000-01-01").gross_profit_cents == 0,
              "a day with no sales has zero profit");

        // The three seeded products (100 each at their own cost) are active too,
        // so compare against an independently computed expectation per product.
        std::int64_t expected_units = 0, expected_cents = 0;
        {
            pos::db::Stmt q(db,
                "SELECT p.cost_price_cents, b.quantity_on_hand FROM products p "
                "JOIN inventory_balances b ON b.product_id = p.id WHERE p.is_active = 1");
            while (q.step()) {
                const std::int64_t cost = q.col_i64(0), qty = q.col_i64(1);
                expected_units += qty;
                expected_cents += qty * cost;
            }
        }
        const StockValuation v = reports.stock_valuation();
        check(v.units == expected_units, "valuation counts whole units on hand");
        check(v.cost_cents == expected_cents &&
                  v.cost_cents == 38 * 900 + 100 * 150 + 100 * 80 + 100 * 400,
              "valuation uses each product's current cost price");
        check(v.product_count == 4, "valuation covers the active catalog (3 seeds + 1)");
        {
            pos::db::Stmt q(db,
                "SELECT quantity_on_hand FROM inventory_balances WHERE product_id=?1");
            q.bind(1, pid);
            check(q.step() && q.col_i64(0) == 38, "fixture: the lamp has 38 units left");
        }

        // Voided sales drop out of profit.
        sales.void_sale(out.sale_id, admin, "reports check");
        check(reports.profit_summary(biz_today).revenue_net_cents == 0,
              "a voided sale contributes no revenue");

        // CSV export.
        std::string error;
        check(reports.export_daily_csv(biz_today, csv_path, &error),
              "export_daily_csv writes the file");
        const std::string csv = read_file(csv_path);
        check(csv.rfind("date,metric,value_cents", 0) == 0, "CSV has a header row");
        check(csv.find(",net_receipts_cents,") != std::string::npos &&
                  csv.find(",gross_profit_cents,") != std::string::npos &&
                  csv.find(",transactions,0") != std::string::npos,
              "CSV carries receipts, profit and transaction metrics");

        error.clear();
        check(!reports.export_daily_csv(biz_today,
                                        "tests/no_such_dir/x.csv", &error) &&
                  !error.empty(),
              "an unwritable path fails with a clear error");

        std::remove(csv_path.c_str());
        remove_db(db_path);

        std::printf(g_failures == 0 ? "\nALL STAGE 12 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
