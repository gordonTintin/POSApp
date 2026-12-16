// Stage 17a-1 verification: additive location dimension.
//
//   * inventory_balances and stock_movements gain a nullable location_id, every
//     existing row is backfilled to 'Main', and the unique index on
//     (product_id, location_id) rejects a second balance for the same product at
//     Main. The inventory_balances primary key is still product_id at this stage.
//
// Run from the repository root:
//   out\build\x64-debug\stage14_location_test.exe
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
        std::printf("\n-- Stage 17a-1: location dimension --\n");
        const std::string db_path = "tests/stage14_location.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        check(Migrator::target_version() >= 15, "migration reaches v15 or later");
        check(db.has_column("inventory_balances", "location_id"),
              "inventory_balances.location_id exists");
        check(db.has_column("stock_movements", "location_id"),
              "stock_movements.location_id exists");

        LocationRepository locations(db);
        const std::int64_t main_id = locations.main_location_id();
        check(main_id > 0, "Main location is seeded");
        check(scalar(db, "SELECT COUNT(*) FROM locations WHERE name='Main' AND is_active=1") == 1,
              "exactly one active 'Main' location");

        // --- backfill: every existing row has a non-null location ------------
        check(scalar(db, "SELECT COUNT(*) FROM inventory_balances WHERE location_id IS NULL") == 0,
              "every inventory_balances row has a location_id");
        check(scalar(db, "SELECT COUNT(*) FROM inventory_balances WHERE location_id <> " +
                         std::to_string(main_id)) == 0,
              "every existing balance is at Main");
        check(scalar(db, "SELECT COUNT(*) FROM stock_movements WHERE location_id IS NULL") == 0,
              "every stock_movements row has a location_id");

        // --- the unique index rejects a duplicate (product_id, Main) ---------
        const std::int64_t pid = scalar(db, "SELECT id FROM products WHERE sku='SKU-001'");
        check(scalar(db, "SELECT COUNT(*) FROM inventory_balances WHERE product_id=" +
                         std::to_string(pid)) == 1,
              "fixture: SKU-001 has one balance row");

        const std::string dup = error_of([&] {
            db.exec("INSERT INTO inventory_balances (product_id, location_id, quantity_on_hand) "
                    "VALUES (" + std::to_string(pid) + ", " +
                    std::to_string(main_id) + ", 5)");
        });
        check(dup.find("UNIQUE constraint failed") != std::string::npos,
              "a duplicate (product_id, Main) is rejected by the unique index");

        // --- after 17a-3 the composite (product_id, location_id) key is the PK
        // and a second location's balance is now allowed (v16). Pre-v16 this
        // insert was rejected by the old product_id primary key.
        db.exec("INSERT OR IGNORE INTO locations (name) VALUES ('Secondary')");
        const std::int64_t second =
            db.scalar_int("SELECT id FROM locations WHERE name='Secondary'");
        db.exec("INSERT INTO inventory_balances (product_id, location_id, quantity_on_hand) "
                "VALUES (" + std::to_string(pid) + ", " + std::to_string(second) + ", 0)");
        check(scalar(db, "SELECT COUNT(*) FROM inventory_balances WHERE product_id=" +
                         std::to_string(pid)) == 2,
              "a second location's balance now coexists with Main (composite PK)");

        // --- a sale records its location --------------------------------------
        UserRepository users(db);
        SalesRepository sales(db);
        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        SaleInput in;
        in.cashier_id  = admin;
        in.tender_type = "CASH";
        in.tendered_amount = 1000;
        in.location_id     = main_id;
        in.lines.push_back({pid, 1, 0, 0});
        const SaleOutput out = sales.record_sale(in);
        check(scalar(db, "SELECT COUNT(*) FROM stock_movements WHERE reason='SALE' "
                         "AND reference='" + out.receipt_no + "' AND location_id=" +
                         std::to_string(main_id)) == 1,
              "a sale's stock movement carries the Main location_id");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 17a-1 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
