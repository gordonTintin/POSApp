// Stage 17a-5 verification: Main-only sale and receive path.
//
//   * a sale at Main and stock_for(Main) agree (the 17a-2 invariant, still true);
//   * a sale decrements only Main and leaves a second location's balance alone
//     (the sale path never receives a location selector);
//   * main_location_id() resolves to the one active 'Main' row.
// The PO-receive half of the helper is proven by the 17b suite.
//
// Run from the repository root:
//   out\build\x64-debug\stage18_main_location_test.exe
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"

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

std::int64_t scalar(DatabaseManager& db, const std::string& sql) {
    return db.scalar_int(sql);
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 17a-5: Main-only sale and PO receive --\n");
        const std::string db_path = "tests/stage18_main_location.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        LocationRepository locations(db);
        ProductRepository products(db);
        SalesRepository sales(db);


        const std::int64_t main_id = locations.main_location_id();
        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");

        db.exec("INSERT OR IGNORE INTO locations (name) VALUES ('Secondary')");
        const std::int64_t second = scalar(db, "SELECT id FROM locations WHERE name='Secondary'");

        const std::int64_t pid = scalar(db, "SELECT id FROM products WHERE sku='SKU-001'");
        // Give Secondary a distinct balance so "untouched" is measurable.
        db.exec("INSERT INTO inventory_balances (product_id, location_id, quantity_on_hand) "
                "VALUES (" + std::to_string(pid) + ", " + std::to_string(second) + ", 7)");
        const std::int64_t main_before   = products.stock_for(pid, main_id);
        const std::int64_t second_before = products.stock_for(pid, second);

        // --- sale at Main -----------------------------------------------------
        SaleInput in;
        in.cashier_id      = admin;
        in.tender_type     = "CASH";
        in.tendered_amount = 5000;   // 4 x 300 + 15% tax = 1380
        in.location_id     = main_id;
        in.lines.push_back({pid, 4, 0, 0});
        sales.record_sale(in);

        check(products.stock_for(pid, main_id) == main_before - 4,
              "the sale decrements Main by 4");
        check(products.stock_for(pid, second) == second_before,
              "a second location's balance is untouched by the sale");
        check(products.stock_for(pid, main_id) ==
                  scalar(db, "SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                             std::to_string(pid) + " AND location_id=" + std::to_string(main_id)),
              "stock_for(Main) and the Main balance row agree");

        // --- the helper resolves to the single active Main --------------------
        check(main_id == scalar(db, "SELECT id FROM locations WHERE name='Main' AND is_active=1"),
              "main_location_id() resolves to the active Main location");
        check(locations.main_location_id() == main_id,
              "main_location_id() is stable across calls");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 17a-5 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
