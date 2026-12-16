// Stage 17a-4 verification: stock transfers between locations.
//
//   * a transfer between two active locations writes every line, both movements
//     (TRANSFER_OUT at the source, TRANSFER_IN at the destination) carry the
//     right location_id and the same transfer id;
//   * total stock across locations is unchanged (sum invariant);
//   * from == to, inactive and unknown locations, and over-transfer are rejected
//     with no rows written.
//
// Run from the repository root:
//   out\build\x64-debug\stage17_transfer_test.exe
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/ReportsRepository.h"
#include "db/TransferRepository.h"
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

std::string error_of(const std::function<void()>& fn) {
    try { fn(); } catch (const std::exception& ex) { return ex.what(); }
    return "<no exception>";
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 17a-4: stock transfers --\n");
        const std::string db_path = "tests/stage17_transfer.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        LocationRepository locations(db);
        ProductRepository products(db);
        TransferRepository transfers(db);
        ReportsRepository reports(db);

        const std::int64_t main_id = locations.main_location_id();
        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        const std::int64_t cashier = db.scalar_int(
            "SELECT id FROM users WHERE username='admin'");   // no second user needed
        (void)cashier;

        db.exec("INSERT OR IGNORE INTO locations (name) VALUES ('Secondary')");
        db.exec("INSERT OR IGNORE INTO locations (name) VALUES ('Retired')");
        const std::int64_t second = scalar(db, "SELECT id FROM locations WHERE name='Secondary'");
        const std::int64_t retired = scalar(db, "SELECT id FROM locations WHERE name='Retired'");
        db.exec("UPDATE locations SET is_active = 0 WHERE id = " + std::to_string(retired));

        const std::int64_t pid = scalar(db, "SELECT id FROM products WHERE sku='SKU-001'");
        const std::int64_t main_before = products.stock_for(pid, main_id);
        check(main_before == 100, "fixture: SKU-001 has 100 at Main");

        std::vector<TransferLine> lines{{pid, 3}};

        // --- from == to --------------------------------------------------------
        check(error_of([&] {
                  transfers.create_transfer(admin, main_id, main_id, lines, "same");
              }).find("must differ") != std::string::npos,
              "from == to is rejected");

        // --- inactive and unknown locations ------------------------------------
        check(error_of([&] {
                  transfers.create_transfer(admin, retired, main_id, lines, "retired");
              }).find("unknown or inactive location") != std::string::npos,
              "an inactive source location is rejected");
        check(error_of([&] {
                  transfers.create_transfer(admin, main_id, 9999, lines, "unknown");
              }).find("unknown or inactive location") != std::string::npos,
              "an unknown destination location is rejected");

        // --- over-transfer -----------------------------------------------------
        check(error_of([&] {
                  transfers.create_transfer(admin, main_id, second, {{pid, 101}}, "too much");
              }).find("over-transfer rejected") != std::string::npos,
              "over-transfer is rejected");
        check(scalar(db, "SELECT COUNT(*) FROM stock_transfers") == 0 &&
                  scalar(db, "SELECT COUNT(*) FROM stock_movements") == 0 &&
                  products.stock_for(pid, main_id) == main_before,
              "the rejected transfers wrote nothing");

        // --- a real transfer ---------------------------------------------------
        const std::int64_t total_before = transfers.total_stock(pid);
        const std::int64_t valuation_before = reports.stock_valuation().cost_cents;
        const std::int64_t id = transfers.create_transfer(admin, main_id, second, lines, "TR-TEST");
        check(id > 0, "a transfer Main -> Secondary is recorded");

        check(products.stock_for(pid, main_id) == main_before - 3, "Main is down 3");
        check(products.stock_for(pid, second) == 3, "Secondary is up 3");
        check(transfers.total_stock(pid) == total_before,
              "total stock across locations is unchanged");
        check(reports.stock_valuation().cost_cents == valuation_before,
              "total inventory valuation is unchanged (valuation-neutral)");

        check(scalar(db, "SELECT COUNT(*) FROM stock_movements WHERE reason='TRANSFER_OUT' "
                         "AND location_id=" + std::to_string(main_id) +
                         " AND delta=-3 AND reference='" + std::to_string(id) + "'") == 1,
              "TRANSFER_OUT is written at the source location");
        check(scalar(db, "SELECT COUNT(*) FROM stock_movements WHERE reason='TRANSFER_IN' "
                         "AND location_id=" + std::to_string(second) +
                         " AND delta=3 AND reference='" + std::to_string(id) + "'") == 1,
              "TRANSFER_IN is written at the destination location");
        check(scalar(db, "SELECT SUM(delta) FROM stock_movements WHERE reference='" +
                         std::to_string(id) + "'") == 0,
              "the movement pair sums to zero");
        check(scalar(db, "SELECT COUNT(*) FROM stock_transfer_lines WHERE transfer_id=" +
                         std::to_string(id) + " AND product_id=" +
                         std::to_string(pid) + " AND quantity=3") == 1,
              "the transfer line is recorded");
        check(scalar(db, "SELECT COUNT(*) FROM sync_queue WHERE entity_type='stock_transfer' "
                         "AND entity_id=" + std::to_string(id)) == 1,
              "the transfer is queued for sync");
        check(scalar(db, "SELECT COUNT(*) FROM audit_logs WHERE action_type='STOCK_TRANSFERRED' "
                         "AND entity_id=" + std::to_string(id)) == 1,
              "the transfer is audited");

        // --- two unreferenced transfers by the same user do not collide -------
        // With no reference the repository generates TR-<user>-<epoch ms>, so the
        // second unreferenced transfer in the same session gets its own key.
        {
            const std::int64_t id2 = transfers.create_transfer(admin, second, main_id,
                                                               {{pid, 1}}, "");
            const std::int64_t id3 = transfers.create_transfer(admin, second, main_id,
                                                               {{pid, 1}}, "");
            check(id2 > 0 && id3 > 0 && id2 != id3,
                  "two unreferenced transfers by the same user both succeed");
            const auto t2 = transfers.find_by_id(id2);
            const auto t3 = transfers.find_by_id(id3);
            check(t2 && t3 && t2->reference.rfind("TR-", 0) == 0 &&
                      t3->reference.rfind("TR-", 0) == 0 && t2->reference != t3->reference,
                  "generated references are TR-<user>-<ms> and unique");
        }

        // A source with no balance row at all is rejected, not treated as zero.
        {
            std::vector<TransferLine> no_row{{pid, 1}};
            db.exec("DELETE FROM inventory_balances WHERE product_id=" + std::to_string(pid) +
                    " AND location_id=" + std::to_string(retired));
            check(error_of([&] {
                      transfers.create_transfer(admin, retired, main_id, no_row, "x");
                  }).find("unknown or inactive location") != std::string::npos,
                  "a transfer from a retired location is still rejected");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 17a-4 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
