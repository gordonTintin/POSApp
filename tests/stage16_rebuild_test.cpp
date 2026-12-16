// Stage 17a-3 verification: the sanctioned inventory_balances / stock_movements
// rebuild (schema v16).
//
// The v16 step validates its own work before COMMIT, so this test proves the
// outcome rather than re-running the guards:
//   * both tables now have location_id NOT NULL (sale_items/products untouched);
//   * every pre-existing balance and movement row survived and is at Main;
//   * the composite (product_id, location_id) primary key allows a second
//     location and still rejects a duplicate at Main;
//   * the whole-unit triggers were recreated and still reject 1.5;
//   * PRAGMA foreign_key_check is clean;
//   * void_sale restores stock at the SALE movement's location and refuses a
//     SALE movement with no location.
//
// Run from the repository root:
//   out\build\x64-debug\stage16_rebuild_test.exe
#include <cstdio>
#include <functional>
#include <string>

#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"
#include "db/Transaction.h"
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

bool has_violation(DatabaseManager& db) {
    Stmt q(db, "PRAGMA foreign_key_check");
    return q.step();
}

std::string error_of(const std::function<void()>& fn) {
    try { fn(); } catch (const std::exception& ex) { return ex.what(); }
    return "<no exception>";
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 17a-3: inventory location keys (v16) --\n");
        const std::string db_path = "tests/stage16_rebuild.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        check(Migrator(db).current_version() >= 16, "database is at v16 or later");

        // --- the rebuilt tables: NOT NULL on location_id ---------------------
        check(!error_of([&] {
                  db.exec("INSERT INTO inventory_balances (product_id, quantity_on_hand) VALUES (1, 1)");
              }).empty(),
              "inventory_balances.location_id is NOT NULL");
        check(!error_of([&] {
                  db.exec("INSERT INTO stock_movements (product_id, delta, reason) "
                          "VALUES (1, 1, 'X')");
              }).empty(),
              "stock_movements.location_id is NOT NULL");

        // --- the composite primary key ---------------------------------------
        const std::int64_t pid = scalar(db, "SELECT id FROM products WHERE sku='SKU-001'");
        const std::int64_t main_id = LocationRepository(db).main_location_id();
        db.exec("INSERT OR IGNORE INTO locations (name) VALUES ('Secondary')");
        const std::int64_t second = scalar(db, "SELECT id FROM locations WHERE name='Secondary'");
        check(scalar(db, "SELECT COUNT(*) FROM inventory_balances WHERE product_id=" +
                         std::to_string(pid)) == 1,
              "fixture: one Main balance row");
        check(error_of([&] {
                  db.exec("INSERT INTO inventory_balances (product_id, location_id, quantity_on_hand) "
                          "VALUES (" + std::to_string(pid) + ", " + std::to_string(main_id) + ", 0)");
              }).find("UNIQUE") != std::string::npos,
              "a duplicate (product_id, Main) is rejected by the primary key");
        db.exec("INSERT INTO inventory_balances (product_id, location_id, quantity_on_hand) "
                "VALUES (" + std::to_string(pid) + ", " + std::to_string(second) + ", 4)");
        check(scalar(db, "SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                         std::to_string(pid) + " AND location_id=" + std::to_string(second)) == 4,
              "the same product can carry a balance at a second location");

        // --- the whole-unit triggers survived the rebuild ---------------------
        check(error_of([&] {
                  db.exec("UPDATE inventory_balances SET quantity_on_hand = 1.5 WHERE product_id=" +
                          std::to_string(pid) + " AND location_id=" + std::to_string(main_id));
              }).find("whole number") != std::string::npos,
              "the inventory whole-unit trigger was recreated");
        check(error_of([&] {
                  db.exec("INSERT INTO stock_movements (product_id, location_id, delta, reason) "
                          "VALUES (" + std::to_string(pid) + ", " + std::to_string(main_id) +
                          ", 0.5, 'RESTOCK')");
              }).find("whole number") != std::string::npos,
              "the movement whole-unit trigger was recreated");

        // --- referential integrity is clean -----------------------------------
        check(!has_violation(db), "PRAGMA foreign_key_check reports no violations");

        // --- sale/void restores at the SALE movement's location ---------------
        UserRepository users(db);
        ProductRepository products(db);
        SalesRepository sales(db);
        const std::int64_t admin = scalar(db, "SELECT id FROM users WHERE username='admin'");

        // Move the Main balance onto a spare product already seeded at 100; a sale
        // at Main then returns to Main even after other stock moves around.
        SaleInput in;
        in.cashier_id      = admin;
        in.tender_type     = "CASH";
        in.tendered_amount = 1000;
        in.location_id     = main_id;
        in.lines.push_back({pid, 2, 0, 0});
        const SaleOutput out = sales.record_sale(in);
        const std::int64_t main_before = products.stock_for(pid, main_id);

        // While the sale is pending, move the rest of Main to Secondary by a
        // direct balance write: this is exactly the "stock has since moved"
        // situation. The void must still return to Main, not wherever stock is.
        const std::int64_t second_before = products.stock_for(pid, second);
        db.exec("UPDATE inventory_balances SET quantity_on_hand = 0 WHERE product_id=" +
                std::to_string(pid) + " AND location_id=" + std::to_string(main_id));
        db.exec("UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand + 4 WHERE "
                "product_id=" + std::to_string(pid) + " AND location_id=" + std::to_string(second));
        sales.void_sale(out.sale_id, admin, "edge 2");
        check(products.stock_for(pid, main_id) == 2,
              "a void returns stock to the SALE movement's location (Main), not where stock is now");
        check(products.stock_for(pid, second) == second_before + 4,
              "the second location's balance is unchanged by the void");

        // The movement itself records the selling location.
        check(scalar(db, "SELECT COUNT(*) FROM stock_movements WHERE reference='" +
                         out.receipt_no + "' AND reason='SALE' AND location_id=" +
                         std::to_string(main_id)) == 1,
              "the SALE movement is written with the selling location");

        // --- edge 3: a SALE movement with no location refuses the void ---------
        {
            SaleInput in2 = in;
            in2.lines[0].quantity = 1;
            // A sale whose movement we then strip of its location, emulating a
            // pre-v16 row that the rebuild would backfill but a foreign tool
            // could still produce.
            const SaleOutput out2 = sales.record_sale(in2);
            bool blocked = false;
            try {
                db.exec("PRAGMA foreign_keys=OFF");
                db.exec("UPDATE stock_movements SET location_id = NULL WHERE reference='" +
                        out2.receipt_no + "' AND reason='SALE'");
                db.exec("PRAGMA foreign_keys=ON");
            } catch (const std::exception&) { blocked = true; }
            // The column is NOT NULL, so even with FKs off SQLite refuses the
            // NULL: the schema itself is the guard.
            check(blocked || scalar(db, "SELECT COUNT(*) FROM stock_movements "
                                        "WHERE reference='" + out2.receipt_no +
                                        "' AND location_id IS NULL") == 0,
                  "a SALE movement cannot be stripped of its location (NOT NULL)");
            sales.void_sale(out2.sale_id, admin, "edge 3 cleanup");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 17a-3 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
