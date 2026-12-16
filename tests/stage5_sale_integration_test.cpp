// Stage 5 verification: sale/void integration with the Stage 3/4 domain
// records (electrical stock, payments ledger, audit + outbox) inside a single
// atomic transaction.
//
//   * record_sale writes an INBOUND payment row keyed to the sale (amount =
//     grand_total, method = tender) atomically with the sale, items, stock
//     decrement, movements, audit and outbox rows.
//   * record_sale validates the acting cashier (unknown/inactive => denied).
//   * void_sale restores stock, reverses every payment row of the sale (each
//     deletion traced by its own outbox DELETE), and records the refund in
//     the audit + outbox, all atomically.
//   * any failure leaves zero partial rows across every table.
//
// Run from the repository root:
//   out\build\x64-debug\stage5_sale_integration_test.exe
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <vector>

#include "core/Sha256.h"
#include "db/Authz.h"
#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/PaymentRepository.h"
#include "db/ProductRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"
#include "db/Transaction.h"
#include "db/UserRepository.h"

using namespace pos::db;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) {
        std::printf("ok   : %s\n", what.c_str());
    } else {
        ++g_failures;
        std::printf("FAIL : %s\n", what.c_str());
    }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

struct Fixture {
    std::string path;
    DatabaseManager db;
    UserRepository users;
    ProductRepository products;
    SalesRepository sales;

    std::int64_t admin_id = 0;
    std::int64_t cashier_id = 0;
    std::int64_t product_id = 0;   // an electrical product with stock
    std::int64_t location_id = 0;  // Main

    explicit Fixture(const std::string& name)
        : path(open(name)), db(path), users(db), products(db), sales(db) {
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        admin_id   = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        cashier_id = users.create_user(admin_id, "cashier", "4321", "Cashier");

        pos::core::ElectricalProductInput p;
        p.sku                 = "SKT-13A";
        p.name                = "13A socket";
        p.unit_type           = "PCS";
        p.nominal_voltage     = "230V";
        p.current_or_wattage  = "13A";
        p.cost_price_cents    = 1000;
        p.selling_price_cents = 2000;
        p.tax_rate_bps        = 1500;   // 15%
        product_id = products.create_electrical(admin_id, p, 50);
        location_id = LocationRepository(db).main_location_id();
    }

    static std::string open(const std::string& name) {
        const std::string p = "tests/stage5_" + name + ".db";
        remove_db(p);
        return p;
    }
    ~Fixture() { remove_db(path); }

    std::int64_t scalar(const std::string& sql) { return db.scalar_int(sql); }
    std::int64_t audit(const std::string& action) {
        return db.scalar_int("SELECT COUNT(*) FROM audit_logs WHERE action_type='" + action + "'");
    }
    std::int64_t outbox() { return db.scalar_int("SELECT COUNT(*) FROM sync_queue"); }
};

template <typename F>
std::string error_of(F&& f) {
    try {
        f();
    } catch (const std::exception& ex) {
        return ex.what();
    }
    return "<no exception>";
}

// A single-line cash sale of one unit.
SaleInput cash_sale(std::int64_t cashier_id, std::int64_t product_id,
                        std::int64_t location_id) {
    SaleInput in;
    in.cashier_id      = cashier_id;
    in.tender_type     = "CASH";
    in.tendered_amount = 3000;   // plenty of change
    in.location_id     = location_id;
    SaleLineInput l;
    l.product_id = product_id;
    l.quantity   = 1;
    in.lines.push_back(l);
    return in;
}

} // namespace

// Forward-declared helper (defined after the test bodies).
namespace pos::db {
struct PaymentInput;
}

std::int64_t record_payment(DatabaseManager& db, std::int64_t actor_id, const PaymentInput& in);

// ---------------------------------------------------------------------------
// 1. record_sale writes the payment ledger atomically
// ---------------------------------------------------------------------------
static void test_record_sale_payment() {
    std::printf("\n-- record_sale writes the payment ledger --\n");
    Fixture f("record");

    const std::int64_t outbox_before = f.outbox();
    const std::int64_t pay_before    = f.scalar("SELECT COUNT(*) FROM payments");

    const SaleOutput out = f.sales.record_sale(cash_sale(f.cashier_id, f.product_id, f.location_id));
    check(out.sale_id > 0, "sale recorded");
    // 1x PCS @ 2000, 15% tax = 2000 + 300 = 2300.
    check(out.grand_total == 2300, "grand total is 2300 (2000 + 15% tax)");

    check(f.scalar("SELECT COUNT(*) FROM payments") == pay_before + 1,
          "record_sale writes exactly one payment row");
    check(f.scalar("SELECT COUNT(*) FROM payments WHERE direction='INBOUND_CUSTOMER' "
                   "AND reference_type='SALE' AND reference_id=" + std::to_string(out.sale_id) +
                   " AND amount_cents=" + std::to_string(out.grand_total) +
                   " AND method='CASH'") == 1,
          "the payment is INBOUND/SALE keyed to the sale for the grand total");
    check(f.scalar("SELECT COUNT(*) FROM payments p JOIN sale_items si ON si.sale_id=p.reference_id "
                   "WHERE p.reference_id=" + std::to_string(out.sale_id)) >= 1,
          "the payment row references the same sale as the sale items");

    // PaymentRepository::list reads it (read-only share with the finance page).
    check(f.scalar("SELECT COUNT(*) FROM payments p JOIN users u ON u.id=p.recorded_by "
                   "WHERE p.reference_id=" + std::to_string(out.sale_id) +
                   " AND u.username='cashier'") == 1,
          "the payment records the cashier as the recorded_by user");

    // Single atomic audit + outbox.
    check(f.audit("SALE_CREATED") == 1, "one SALE_CREATED audit row");
    check(f.outbox() == outbox_before + 3,
          "sale + one stock movement + one payment outbox rows");
    const std::int64_t payment_id =
        f.scalar("SELECT id FROM payments WHERE reference_type='SALE' AND reference_id=" +
                 std::to_string(out.sale_id));
    check(payment_id > 0 &&
              f.scalar("SELECT COUNT(*) FROM sync_queue WHERE entity_type='payment' "
                       "AND entity_key='payment:" + std::to_string(payment_id) + "'") == 1,
          "payment is traced through the outbox with its own entity key");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                   "WHERE a.action_type='SALE_CREATED' AND a.entity_type='sale' "
                   "AND a.entity_id=" + std::to_string(out.sale_id)) == 1,
          "sale audit row is linked to its outbox row");

    // Stock decremented; whole units preserved.
    check(f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                   std::to_string(f.product_id)) == 49,
          "stock decremented to 49 (whole units)");
    check(f.scalar("SELECT COUNT(*) FROM stock_movements WHERE reason='SALE'") == 1,
          "one SALE stock movement");
}

// ---------------------------------------------------------------------------
// 2. record_sale validates the cashier
// ---------------------------------------------------------------------------
static void test_record_sale_authz() {
    std::printf("\n-- record_sale authorization --\n");
    Fixture f("authz");

    const std::int64_t sales_before  = f.scalar("SELECT COUNT(*) FROM sales");
    const std::int64_t pays_before   = f.scalar("SELECT COUNT(*) FROM payments");
    const std::int64_t audit_before  = f.scalar("SELECT COUNT(*) FROM audit_logs");
    const std::int64_t outbox_before = f.outbox();
    const std::int64_t stock_before =
        f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                 std::to_string(f.product_id));

    // Unknown cashier.
    check(error_of([&] { f.sales.record_sale(cash_sale(999999, f.product_id, f.location_id)); }).find(
              "record_sale: unknown user") != std::string::npos,
          "record_sale rejects an unknown cashier");

    // Inactive cashier.
    f.db.exec("UPDATE users SET is_active = 0 WHERE id = " + std::to_string(f.cashier_id));
    check(error_of([&] { f.sales.record_sale(cash_sale(f.cashier_id, f.product_id, f.location_id)); }).find(
              "record_sale: inactive user") != std::string::npos,
          "record_sale rejects an inactive cashier");

    check(f.scalar("SELECT COUNT(*) FROM sales") == sales_before &&
              f.scalar("SELECT COUNT(*) FROM payments") == pays_before,
          "denied sales wrote no sale or payment rows");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_before &&
              f.outbox() == outbox_before,
          "denied sales wrote no audit or outbox rows");
    check(f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                   std::to_string(f.product_id)) == stock_before,
          "denied sales left stock unchanged");
    check(!in_transaction(f.db), "no transaction left open after denials");
}

// ---------------------------------------------------------------------------
// 3. void_sale reverses the payment and restores stock atomically
// ---------------------------------------------------------------------------
static void test_void_reversal() {
    std::printf("\n-- void_sale reverses the payment --\n");
    Fixture f("void");

    const SaleOutput out = f.sales.record_sale(cash_sale(f.cashier_id, f.product_id, f.location_id));
    const std::int64_t sale_payment =
        f.scalar("SELECT COUNT(*) FROM payments WHERE reference_type='SALE' AND reference_id=" +
                 std::to_string(out.sale_id));
    check(sale_payment == 1, "fixture: sale has one payment row");

    const std::int64_t outbox_before = f.outbox();
    f.sales.void_sale(out.sale_id, f.admin_id, "customer changed mind");

    check(f.scalar("SELECT COUNT(*) FROM sales WHERE id=" + std::to_string(out.sale_id) +
                   " AND status='VOIDED'") == 1,
          "sale marked VOIDED");
    check(f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                   std::to_string(f.product_id)) == 50,
          "stock restored to 50 (whole units)");
    check(f.scalar("SELECT COUNT(*) FROM stock_movements WHERE reason='VOID_RESTORE'") == 1,
          "one VOID_RESTORE stock movement");

    // The sale's payment is reversed.
    check(f.scalar("SELECT COUNT(*) FROM payments WHERE reference_type='SALE' AND reference_id=" +
                   std::to_string(out.sale_id)) == 0,
          "the sale's payment row is reversed on void");

    // Audit + outbox record the refund.
    check(f.audit("SALE_VOIDED") == 1, "one SALE_VOIDED audit row");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a "
                   "WHERE a.action_type='SALE_VOIDED' AND a.entity_type='sale' AND a.entity_id=" +
                   std::to_string(out.sale_id) + " AND json_extract(a.details_json, '$.refunded_cents')=" +
                   std::to_string(out.grand_total)) == 1,
          "the void audit records the refunded amount");
    check(f.scalar("SELECT COUNT(*) FROM sync_queue WHERE entity_type='sale' "
                   "AND operation='UPDATE' AND entity_key='sale:" +
                   std::to_string(out.sale_id) + "'") == 1,
          "the void outbox row carries the sale entity key");
    check(f.outbox() == outbox_before + 3,
          "void adds the sale UPDATE + one payment DELETE + one VOID_RESTORE movement");
}

// ---------------------------------------------------------------------------
// 3b. void_sale reverses EVERY payment row linked to the sale, and each
//     deletion is recorded as its own outbox DELETE entry.
// ---------------------------------------------------------------------------
static void test_void_reverses_all_payments() {
    std::printf("\n-- void_sale reverses all linked payments --\n");
    Fixture f("void_multi");

    // A completed sale writes its checkout payment row.
    const SaleOutput out = f.sales.record_sale(cash_sale(f.cashier_id, f.product_id, f.location_id));

    // Two extra collections against the same sale (e.g. split tender): the
    // payments ledger allows several INBOUND/SALE rows for one sale id.
    pos::db::PaymentInput extra_a;
    extra_a.direction      = "INBOUND_CUSTOMER";
    extra_a.reference_type = "SALE";
    extra_a.reference_id   = out.sale_id;
    extra_a.amount_cents   = 700;
    extra_a.method         = "CARD";
    const std::int64_t extra_a_id = record_payment(f.db, f.cashier_id, extra_a);

    pos::db::PaymentInput extra_b;
    extra_b.direction      = "INBOUND_CUSTOMER";
    extra_b.reference_type = "SALE";
    extra_b.reference_id   = out.sale_id;
    extra_b.amount_cents   = 500;
    extra_b.method         = "MOBILE_MONEY";
    const std::int64_t extra_b_id = record_payment(f.db, f.cashier_id, extra_b);

    check(f.scalar("SELECT COUNT(*) FROM payments WHERE direction='INBOUND_CUSTOMER' "
                   "AND reference_type='SALE' AND reference_id=" +
                   std::to_string(out.sale_id)) == 3,
          "fixture: the sale has three payment rows");

    const std::int64_t deleted_outbox_before = f.scalar(
        "SELECT COUNT(*) FROM sync_queue WHERE entity_type='payment' AND operation='DELETE'");
    const std::int64_t outbox_before = f.outbox();

    f.sales.void_sale(out.sale_id, f.admin_id, "multi payment void");

    check(f.scalar("SELECT COUNT(*) FROM payments WHERE direction='INBOUND_CUSTOMER' "
                   "AND reference_type='SALE' AND reference_id=" +
                   std::to_string(out.sale_id)) == 0,
          "void_sale deletes every payment row of the sale, not just the last one");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a WHERE a.action_type='SALE_VOIDED' "
                   "AND a.entity_id=" + std::to_string(out.sale_id) +
                   " AND json_extract(a.details_json, '$.refunded_cents')=" +
                   std::to_string(out.grand_total + 1200) +
                   " AND json_array_length(json_extract(a.details_json, '$.payment_reversed_ids'))=3") == 1,
          "the void audit sums the refund and lists all three reversed ids");

    check(f.scalar("SELECT COUNT(*) FROM sync_queue WHERE entity_type='payment' "
                   "AND operation='DELETE'") == deleted_outbox_before + 3,
          "one payment DELETE outbox row per reversed payment");
    // The outbox rows carry the void's own audit id (write_audit_and_enqueue
    // returns it), and their entity keys identify the deleted payment rows.
    const std::int64_t void_audit_id = f.scalar(
        "SELECT id FROM audit_logs WHERE action_type='SALE_VOIDED' AND entity_id=" +
        std::to_string(out.sale_id) + " ORDER BY id DESC LIMIT 1");
    check(void_audit_id > 0 &&
              f.scalar("SELECT COUNT(*) FROM sync_queue WHERE entity_type='payment' "
                       "AND operation='DELETE' AND audit_id=" +
                       std::to_string(void_audit_id)) == 3,
          "every payment DELETE row is linked to the void audit");
    check(f.scalar("SELECT COUNT(*) FROM sync_queue WHERE entity_type='payment' "
                   "AND operation='DELETE' AND entity_key IN ('payment:" +
                   std::to_string(extra_a_id) + "', 'payment:" + std::to_string(extra_b_id) +
                   "')") == 2,
          "payment DELETE rows are keyed to the deleted payment ids");
    // Keep extra ids referenced so a build with stricter warnings stays clean.
    check(extra_a_id > 0 && extra_b_id > 0 && extra_a_id != extra_b_id,
          "fixture: the extra payment rows have distinct ids");

    // Happy path above committed: exactly one payment-DELETE per extra row plus
    // the original checkout payment, and the sale UPDATE + one VOID_RESTORE
    // movement for this single-line sale. No partial rows remain.
    check(f.outbox() == outbox_before + 5,
          "void adds sale UPDATE + 3 payment DELETEs + 1 VOID_RESTORE movement");
}

// ---------------------------------------------------------------------------
// 4. Rollback: a failure leaves zero partial rows everywhere
// ---------------------------------------------------------------------------
static void test_rollback() {
    std::printf("\n-- rollback on failure --\n");
    Fixture f("rollback");

    const std::int64_t sales_before = f.scalar("SELECT COUNT(*) FROM sales");
    const std::int64_t items_before = f.scalar("SELECT COUNT(*) FROM sale_items");
    const std::int64_t pays_before  = f.scalar("SELECT COUNT(*) FROM payments");
    const std::int64_t moves_before = f.scalar("SELECT COUNT(*) FROM stock_movements");
    const std::int64_t audit_before = f.scalar("SELECT COUNT(*) FROM audit_logs");
    const std::int64_t outbox_before = f.outbox();
    const std::int64_t stock_before =
        f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                 std::to_string(f.product_id));

    // Fail the outbox write: the sale, items, stock decrement, payment row and
    // audit row are all written first, so everything must roll back.
    f.db.exec("CREATE TEMP TRIGGER fail_outbox BEFORE INSERT ON sync_queue "
              "BEGIN SELECT RAISE(ABORT, 'simulated outbox failure'); END;");
    bool caught = false;
    try {
        f.sales.record_sale(cash_sale(f.cashier_id, f.product_id, f.location_id));
    } catch (const std::exception& ex) {
        caught = std::string(ex.what()).find("outbox failure") != std::string::npos;
    }
    check(caught, "record_sale fails when the outbox write fails");
    check(f.scalar("SELECT COUNT(*) FROM sales") == sales_before &&
              f.scalar("SELECT COUNT(*) FROM sale_items") == items_before &&
              f.scalar("SELECT COUNT(*) FROM payments") == pays_before &&
              f.scalar("SELECT COUNT(*) FROM stock_movements") == moves_before,
          "zero partial sale, item, payment or movement rows");
    check(f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                   std::to_string(f.product_id)) == stock_before,
          "stock unchanged after the rolled-back sale");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_before &&
              f.outbox() == outbox_before,
          "zero partial audit or outbox rows");
    check(!in_transaction(f.db), "no transaction left open");
    f.db.exec("DROP TRIGGER temp.fail_outbox;");

    // A clean retry afterwards commits exactly one sale and one payment.
    const SaleOutput out = f.sales.record_sale(cash_sale(f.cashier_id, f.product_id, f.location_id));
    check(out.sale_id > 0 &&
              f.scalar("SELECT COUNT(*) FROM payments WHERE reference_type='SALE' "
                       "AND reference_id=" + std::to_string(out.sale_id)) == 1,
          "a clean retry commits the sale and its payment");
}

// ---------------------------------------------------------------------------
// 5. A sale payment and a due-reminder payment are independent ledgers
// ---------------------------------------------------------------------------
static void test_independent_ledgers() {
    std::printf("\n-- sale and due-reminder payments are independent --\n");
    Fixture f("ledgers");

    // A customer due reminder.
    f.db.exec("INSERT INTO due_reminders (party_type, party_name, total_amount_cents, "
              "balance_due_cents, due_date, status) "
              "VALUES ('CUSTOMER', 'Jane', 5000, 5000, '2026-12-01', 'PENDING')");
    const std::int64_t reminder_id =
        f.scalar("SELECT id FROM due_reminders WHERE party_name='Jane'");

    // A completed sale against the same customer writes a payment row.
    const SaleOutput out = f.sales.record_sale(cash_sale(f.cashier_id, f.product_id, f.location_id));

    // The reminder is paid down through PaymentRepository (INBOUND / DUE_REMINDER).
    PaymentInput pay;
    pay.direction      = "INBOUND_CUSTOMER";
    pay.reference_type = "DUE_REMINDER";
    pay.reference_id   = reminder_id;
    pay.amount_cents   = 2000;
    pay.method         = "CASH";
    const std::int64_t pay_id = record_payment(f.db, f.cashier_id, pay);
    check(pay_id > 0, "a due-reminder payment is recorded");
    check(f.scalar("SELECT balance_due_cents FROM due_reminders WHERE id=" +
                   std::to_string(reminder_id)) == 3000,
          "the reminder balance reduces to 3000");
    check(f.scalar("SELECT COUNT(*) FROM payments WHERE reference_type='SALE' AND reference_id=" +
                   std::to_string(out.sale_id)) == 1,
          "the sale payment is untouched by the reminder payment");
}

// Inserts a payment through PaymentRepository (a Stage 4 repo) to show the
// sale's own payment row and a reminder payment are independent ledgers.
std::int64_t record_payment(DatabaseManager& db, std::int64_t actor_id, const PaymentInput& in) {
    PaymentRepository repo(db);
    return repo.record(actor_id, in);
}

int main() {
    try {
        test_record_sale_payment();
        test_record_sale_authz();
        test_void_reversal();
        test_void_reverses_all_payments();
        test_rollback();
        test_independent_ledgers();
        std::printf(g_failures == 0 ? "\nALL STAGE 5 CHECKS PASSED\n" : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
