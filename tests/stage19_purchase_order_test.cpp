// Stage 17b verification: purchase orders.
//
//   * lifecycle DRAFT -> SENT -> RECEIVED and DRAFT/SENT -> CANCELLED;
//   * receiving writes PO_RECEIVE stock movements at Main, leaves
//     suppliers.balance_due_cents unchanged and creates no supplier bill;
//   * receiving a non-SENT order is rejected;
//   * a fully received line cannot be received again (over-receipt rejected).
//
// Run from the repository root:
//   out\build\x64-debug\stage19_purchase_order_test.exe
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/PurchaseOrderRepository.h"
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
        std::printf("\n-- Stage 17b: purchase orders --\n");
        const std::string db_path = "tests/stage19_purchase_order.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        LocationRepository locations(db);
        ProductRepository products(db);
        PurchaseOrderRepository orders(db);

        const std::int64_t main_id = locations.main_location_id();
        const std::int64_t admin = scalar(db, "SELECT id FROM users WHERE username='admin'");
        db.exec("INSERT OR IGNORE INTO locations (name) VALUES ('Secondary')");
        const std::int64_t second = scalar(db, "SELECT id FROM locations WHERE name='Secondary'");

        db.exec("INSERT INTO suppliers (name) VALUES ('Apex Cables')");
        const std::int64_t sup = sqlite3_last_insert_rowid(db.raw());
        db.exec("UPDATE suppliers SET balance_due_cents = 2500 WHERE id = " + std::to_string(sup));

        const std::int64_t pid = scalar(db, "SELECT id FROM products WHERE sku='SKU-002'");
        const std::int64_t pid2 = scalar(db, "SELECT id FROM products WHERE sku='SKU-003'");
        const std::int64_t main_before = products.stock_for(pid, main_id);
        const std::int64_t balance_before = scalar(db, "SELECT balance_due_cents FROM suppliers WHERE id=" +
                                                       std::to_string(sup));

        // --- create: DRAFT, exact integer total -------------------------------
        std::vector<PurchaseOrderLineInput> lines{{pid, 5, 250}, {pid2, 3, 100}};
        const std::int64_t po = orders.create(admin, sup, lines, "PO-1");
        check(po > 0, "a purchase order is created");
        {
            const auto loaded = orders.find_by_id(po);
            check(loaded && loaded->status == "DRAFT", "a new order starts as DRAFT");
            check(loaded && loaded->total_cents == 5 * 250 + 3 * 100, "the total is exact (1550)");
            check(loaded && loaded->lines.size() == 2, "both lines are stored");
        }

        // --- receive rejects a non-SENT order ---------------------------------
        check(error_of([&] { orders.receive(admin, po, main_id); }).find("only a SENT order") !=
                  std::string::npos,
              "receiving a DRAFT order is rejected");

        // --- send, then receive at Main --------------------------------------
        orders.send(admin, po);
        check(orders.find_by_id(po)->status == "SENT", "send moves DRAFT -> SENT");
        check(error_of([&] { orders.send(admin, po); }).find("only a DRAFT order") !=
                  std::string::npos,
              "sending a SENT order again is rejected");

        orders.receive(admin, po, main_id);
        check(orders.find_by_id(po)->status == "RECEIVED", "receive moves SENT -> RECEIVED");

        check(products.stock_for(pid, main_id) == main_before + 5, "Main gains 5 of the first line");
        check(scalar(db, "SELECT COUNT(*) FROM stock_movements WHERE reason='PO_RECEIVE' "
                         "AND reference='PO-1' AND location_id=" + std::to_string(main_id)) == 2,
              "one PO_RECEIVE movement per line at Main");
        check(products.stock_for(pid, second) == 0,
              "the second location is untouched by receiving");

        check(scalar(db, "SELECT balance_due_cents FROM suppliers WHERE id=" +
                         std::to_string(sup)) == balance_before,
              "suppliers.balance_due_cents is unchanged by a PO receive");
        check(scalar(db, "SELECT COUNT(*) FROM supplier_bills") == 0,
              "no supplier bill is created by a PO receive");

        // --- over-receipt / re-receipt -----------------------------------------
        check(error_of([&] { orders.receive(admin, po, main_id); }).find("only a SENT order") !=
                  std::string::npos,
              "receiving an already RECEIVED order is rejected");

        {
            const auto loaded = orders.find_by_id(po);
            bool fully = true;
            for (const auto& l : loaded->lines) fully = fully && l.received_units == l.quantity;
            check(fully, "every line reports received_units == ordered quantity");
        }

        // --- cancel: DRAFT -> CANCELLED, received cannot be cancelled ----------
        const std::int64_t po2 = orders.create(admin, sup, {{pid, 1, 10}}, "PO-2");
        orders.cancel(admin, po2);
        check(orders.find_by_id(po2)->status == "CANCELLED", "a DRAFT order can be cancelled");
        check(error_of([&] { orders.cancel(admin, po); }).find("cannot be cancelled") !=
                  std::string::npos,
              "a RECEIVED order cannot be cancelled");
        check(error_of([&] { orders.receive(admin, po2, main_id); }).find("only a SENT order") !=
                  std::string::npos,
              "a CANCELLED order cannot be received");

        // --- validation --------------------------------------------------------
        check(error_of([&] { orders.create(admin, sup, {}, "PO-3"); }).find("at least one line") !=
                  std::string::npos,
              "an order with no lines is rejected");
        check(error_of([&] { orders.create(admin, sup, {{pid, 0, 10}}, "PO-4"); })
                  .find("positive whole units") != std::string::npos,
              "a non-positive quantity is rejected");
        check(error_of([&] { orders.create(admin, 999999, {{pid, 1, 10}}, "PO-5"); })
                  .find("unknown or inactive supplier") != std::string::npos,
              "an unknown supplier is rejected");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 17b CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
