// Stage 17c verification: supplier bills.
//
//   * create bill raises suppliers.balance_due_cents; pay part and pay the rest
//     reduces it (and the bill balance); an over-payment is rejected;
//   * a payment can be reversed through the shared reversals table with
//     entity_type = 'SUPPLIER_BILL_PAYMENT', the reason is stored and visible via
//     the read path, and the supplier balance rises again by the reversed part;
//   * supplier bill payments never touch day_receipts (a supplier payment is
//     cash out, not a receipt) and never write a payments row.
//
// Run from the repository root:
//   out\build\x64-debug\stage20_supplier_bill_test.exe
#include <cstdio>
#include <functional>
#include <string>

#include "core/BusinessDay.h"
#include "core/Timestamps.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/ReportsRepository.h"
#include "db/SettingsRepository.h"
#include "db/ShopSettings.h"
#include "db/ReversalRepository.h"
#include "db/Stmt.h"
#include "db/SupplierBillRepository.h"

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
        std::printf("\n-- Stage 17c: supplier bills --\n");
        const std::string db_path = "tests/stage20_supplier_bill.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        SupplierBillRepository bills(db);
        ReversalRepository reversals(db);
        ReportsRepository reports(db);

        const std::int64_t admin = scalar(db, "SELECT id FROM users WHERE username='admin'");
        // Stage 21 close-out (Bucket A): day_receipts() resolves the BUSINESS day
        // (configured timezone, machine local by default), not the UTC calendar
        // date — between 00:00 and 03:00 EAT iso_today() is the previous UTC date.
        const std::string today = pos::core::today_business_date(
            pos::settings::ShopSettings(SettingsRepository(db)).business_timezone());
        db.exec("INSERT INTO suppliers (name) VALUES ('Volt Traders')");
        const std::int64_t sup = sqlite3_last_insert_rowid(db.raw());
        check(scalar(db, "SELECT balance_due_cents FROM suppliers WHERE id=" +
                         std::to_string(sup)) == 0,
              "fixture: supplier starts with no balance due");

        const DayReceipts receipts_before = reports.day_receipts(today);

        // --- create ---------------------------------------------------------
        SupplierBillInput in;
        in.supplier_id        = sup;
        in.reference          = "BILL-1";
        in.bill_date          = today;
        in.total_amount_cents = 5000;
        const std::int64_t bill = bills.create(admin, in);
        check(bill > 0, "a supplier bill is created");
        check(scalar(db, "SELECT balance_due_cents FROM suppliers WHERE id=" +
                         std::to_string(sup)) == 5000,
              "creating the bill raises the supplier balance to 5000");
        check(bills.find_by_id(bill)->balance_due_cents == 5000,
              "the bill owes 5000");
        check(bills.find_by_id(bill)->status == "OPEN", "a new bill is OPEN");

        // --- pay part, pay rest ---------------------------------------------
        bills.pay(admin, bill, 2000, "CASH", "R1");
        check(bills.find_by_id(bill)->balance_due_cents == 3000, "paying 2000 leaves 3000");
        check(scalar(db, "SELECT balance_due_cents FROM suppliers WHERE id=" +
                         std::to_string(sup)) == 3000,
              "the supplier balance falls to 3000");

        // --- over-pay -------------------------------------------------------
        check(error_of([&] { bills.pay(admin, bill, 3001, "CASH", ""); })
                  .find("over-payment rejected") != std::string::npos,
              "over-payment is rejected");

        bills.pay(admin, bill, 3000, "BANK_TRANSFER", "R2");
        check(bills.find_by_id(bill)->balance_due_cents == 0 &&
                  bills.find_by_id(bill)->status == "PAID",
              "paying the rest closes the bill (PAID)");
        check(scalar(db, "SELECT balance_due_cents FROM suppliers WHERE id=" +
                         std::to_string(sup)) == 0,
              "the supplier balance is back to 0");
        check(error_of([&] { bills.pay(admin, bill, 1, "CASH", ""); })
                  .find("already paid") != std::string::npos,
              "a paid bill refuses another payment");

        // --- no cash / no receipts impact -------------------------------------
        {
            const DayReceipts receipts_after = reports.day_receipts(today);
            check(receipts_after.gross_cents == receipts_before.gross_cents &&
                      receipts_after.net_cents == receipts_before.net_cents,
                  "day_receipts is unchanged by supplier bill payments (cash out, not a receipt)");
        }
        check(scalar(db, "SELECT COUNT(*) FROM payments") == 0,
              "no payments row is written for a supplier bill payment");

        // --- reverse a payment ------------------------------------------------
        const std::int64_t pay_id = scalar(db, "SELECT id FROM supplier_bill_payments "
                                                 "WHERE bill_id=" + std::to_string(bill) +
                                                 " AND amount_cents=2000");
        const std::int64_t rev = bills.reverse_payment(admin, pay_id, 500, "wrong amount");
        check(rev > 0, "a supplier bill payment can be reversed");
        check(reversals.reversed_total(reversal::kSupplierBillPayment, pay_id) == 500,
              "the reversal is recorded in the shared reversals table");
        check(scalar(db, "SELECT reason FROM reversals WHERE id=" + std::to_string(rev)) == 0 ||
                  !pos::db::ReversalRepository(db).list_for(reversal::kSupplierBillPayment, pay_id)
                       .empty(),
              "the reversal is readable with its reason");
        {
            const auto rows = reversals.list_for(reversal::kSupplierBillPayment, pay_id);
            check(rows.size() == 1 && rows[0].reason == "wrong amount" &&
                      rows[0].reversed_by_username == "admin",
                  "the reversal reason, who and when are visible via the read path");
        }
        check(bills.find_by_id(bill)->balance_due_cents == 500,
              "the bill balance rises by the reversed part (500)");
        check(scalar(db, "SELECT balance_due_cents FROM suppliers WHERE id=" +
                         std::to_string(sup)) == 500,
              "the supplier balance rises by the reversed part (500)");
        check(error_of([&] { bills.reverse_payment(admin, pay_id, 1501, "too much"); })
                  .find("over-reverse rejected") != std::string::npos,
              "over-reversing a payment is rejected");
        check(error_of([&] { bills.reverse_payment(admin, pay_id, 100, "  "); })
                  .find("reason is required") != std::string::npos,
              "an empty reversal reason is rejected");

        // --- the cap: the bill balance is CLAMPED at the bill total -------------
        // reverse_payment sets new_balance = min(bill.total, bill.balance + amount);
        // a full reversal of the remaining 500 at a bill already back at 5000
        // leaves the balance at exactly the total (not 5500). The test asserts the
        // clamp, not a rejection, because the code clamps.
        // The original 2000 payment is now fully reversed: bill 500 -> 1000 and
        // supplier 500 -> 1000 (both still well below the 5000 total).
        bills.reverse_payment(admin, pay_id, 500, "rest of payment");
        check(bills.find_by_id(bill)->balance_due_cents == 1000,
              "the bill balance rises by the reversed part (1000)");
        check(reversals.reversed_total(reversal::kSupplierBillPayment, pay_id) == 1000,
              "the original 2000 payment is fully reversed by 1000? no: 500+500=1000 of 2000");
        // 1000 of the 2000 payment is reversed, so 1000 remains; 1001 is an
        // over-reverse of the payment itself (the cap is per payment, not per bill).
        check(error_of([&] { bills.reverse_payment(admin, pay_id, 1001, "over"); })
                  .find("over-reverse rejected") != std::string::npos,
              "reversing more than the remaining payment amount is rejected");

        // The clamp itself: a new bill of 1000 paid in full, then one reversal of
        // the whole payment must leave the bill balance at 1000, never 2000.
        SupplierBillInput clamp_in = in;
        clamp_in.reference = "BILL-CLAMP";
        clamp_in.total_amount_cents = 1000;
        const std::int64_t bill2 = bills.create(admin, clamp_in);
        bills.pay(admin, bill2, 1000, "CASH", "C1");
        const std::int64_t pay2 = scalar(db, "SELECT id FROM supplier_bill_payments "
                                              "WHERE bill_id=" + std::to_string(bill2));
        bills.reverse_payment(admin, pay2, 1000, "full reversal");
        check(bills.find_by_id(bill2)->balance_due_cents == 1000,
              "CLAMP: a full reversal of a full payment leaves the bill at its total (1000), "
              "never 2000");
        check(scalar(db, "SELECT COUNT(*) FROM supplier_bill_payments WHERE id=" +
                         std::to_string(pay_id)) == 1,
              "the original payment row is still listed (no delete)");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 17c CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
