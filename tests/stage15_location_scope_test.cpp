// Stage 17a-2 verification: explicit location on every stock call.
//
//   * stock_for / list_with_stock / adjust_stock / record_sale take a location.
//   * A sale at Main and stock_for at Main agree.
//   * A sale at a location that does not exist (or is inactive) is rejected;
//     there is no implicit "default" location a caller can fall back on.
//
// Run from the repository root:
//   out\build\x64-debug\stage15_location_scope_test.exe
#include <cstdio>
#include <functional>
#include <string>

#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"
#include "db/UserRepository.h"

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

std::int64_t scalar(DatabaseManager& db, const std::string& sql) {
    return db.scalar_int(sql);
}

std::string error_of(const std::function<void()>& fn) {
    try { fn(); } catch (const std::exception& ex) { return ex.what(); }
    return "<no exception>";
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 17a-2: explicit location scope --\n");
        const std::string db_path = "tests/stage15_location_scope.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        UserRepository users(db);
        ProductRepository products(db);
        SalesRepository sales(db);
        LocationRepository locations(db);

        const std::int64_t main_id = locations.main_location_id();
        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        pos::core::ElectricalProductInput p;
        p.sku = "SW-1"; p.name = "Switch";
        p.cost_price_cents = 100; p.selling_price_cents = 200; p.tax_rate_bps = 0;
        const std::int64_t pid = products.create_electrical(admin, p, 10);

        // --- no second location exists yet ----------------------------------
        check(scalar(db, "SELECT COUNT(*) FROM locations") == 1,
              "fixture: only Main exists at this stage");
        check(locations.list().size() == 1, "list() returns Main only");

        // --- a sale at Main and stock_for at Main agree ---------------------
        const std::int64_t before = products.stock_for(pid, main_id);
        check(before == 10, "opening stock is 10 at Main");

        SaleInput in;
        in.cashier_id      = admin;
        in.tender_type     = "CASH";
        in.tendered_amount = 1000;
        in.location_id     = main_id;
        in.lines.push_back({pid, 3, 0, 0});
        sales.record_sale(in);

        const std::int64_t after = products.stock_for(pid, main_id);
        check(after == 7, "a sale at Main decrements the Main balance by 3");
        check(products.stock_for(pid, main_id) ==
                  db.scalar_int("SELECT quantity_on_hand FROM inventory_balances "
                                "WHERE product_id=" + std::to_string(pid) +
                                " AND location_id=" + std::to_string(main_id)),
              "stock_for(Main) reads the Main row");

        // --- a sale at a hypothetical second location is rejected ----------
        {
            const std::string err = error_of([&] {
                SaleInput bad = in;
                bad.location_id = 4242;   // does not exist
                sales.record_sale(bad);
            });
            check(err.find("unknown or inactive location") != std::string::npos,
                  "a sale at a non-existent location is rejected");
        }
        {
            // A location that exists but is retired must also be refused.
            db.exec("INSERT INTO locations (name, is_active) VALUES ('Old', 0)");
            const std::int64_t old_id =
                db.scalar_int("SELECT id FROM locations WHERE name='Old'");
            const std::string err = error_of([&] {
                SaleInput bad = in;
                bad.location_id = old_id;
                sales.record_sale(bad);
            });
            check(err.find("unknown or inactive location") != std::string::npos,
                  "a sale at an inactive location is rejected");
        }
        check(products.stock_for(pid, main_id) == 7,
              "the rejected sales left the Main balance untouched");

        // --- adjust_stock takes the location too ----------------------------
        {
            const std::string err = error_of([&] {
                products.adjust_stock(pid, 1, "RESTOCK", "T", admin, 4242);
            });
            check(err.find("unknown or inactive location") != std::string::npos,
                  "adjust_stock rejects an unknown location");
            products.adjust_stock(pid, 2, "RESTOCK", "T2", admin, main_id);
            check(products.stock_for(pid, main_id) == 9,
                  "adjust_stock at Main changes only the Main balance");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 17a-2 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
