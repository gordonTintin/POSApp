// Stage 15 verification: shared reversals table and net receipts.
//
//   * reverse() appends a reversal row (original untouched), writes an audit
//     row and a sync_queue row with entity_type='reversal'.
//   * Empty reason, non-positive amount, unknown entity and over-reverse are
//     rejected; partial reversals accumulate and the cap is original - reversed.
//   * day_receipts() nets PAYMENT reversals: Gross = X, Reversals = Y, Net = X-Y.
//
// Run from the repository root:
//   out\build\x64-debug\stage12_reversal_test.exe
#include <cstdio>
#include <functional>
#include <string>

#include "core/BusinessDay.h"
#include "core/Sha256.h"
#include "core/Timestamps.h"
#include "db/Authz.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/PaymentRepository.h"
#include "db/ReversalRepository.h"
#include "db/ReportsRepository.h"
#include "db/SettingsRepository.h"
#include "db/ShopSettings.h"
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

std::int64_t record_inbound(DatabaseManager& db, std::int64_t actor, std::int64_t cents) {
    PaymentRepository payments(db);
    PaymentInput in;
    in.direction      = "INBOUND_CUSTOMER";
    in.reference_type = "SALE";     // unlinked standalone collection
    in.reference_id   = 0;
    in.amount_cents   = cents;
    in.method         = "CASH";
    return payments.record(actor, in);
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 15: shared reversals --\n");
        const std::string db_path = "tests/stage12_reversal.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        check(Migrator::target_version() >= 9, "migration reaches v9 or later");

        UserRepository users(db);
        ReversalRepository reversals(db);
        ReportsRepository reports(db);

        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        const std::int64_t cashier = users.create_user(admin, "clerk", "4321", "Cashier");
        // Stage 21 close-out (Bucket A): day_receipts() resolves the BUSINESS day
        // (configured timezone, machine local by default), not the UTC calendar
        // date — between 00:00 and 03:00 EAT iso_today() is the previous UTC date.
        const std::string today = pos::core::today_business_date(
            pos::settings::ShopSettings(SettingsRepository(db)).business_timezone());

        // --- a standalone payment of 1000, then reversal rules ---------------
        const std::int64_t pay = record_inbound(db, cashier, 1000);
        check(pay > 0, "fixture: an inbound payment of 1000 is recorded");

        {
            DayReceipts before = reports.day_receipts(today);
            check(before.gross_cents == 1000 && before.reversal_cents == 0 &&
                      before.net_cents == 1000,
                  "before reversal: Gross 1000, Reversals 0, Net 1000");
        }

        check(error_of([&] { reversals.reverse(cashier, reversal::kPayment, pay, 100, "x"); })
                  .find("Manager role required") != std::string::npos,
              "a Cashier cannot reverse a payment");
        check(error_of([&] { reversals.reverse(admin, reversal::kPayment, pay, 100, "  "); })
                  .find("reason is required") != std::string::npos,
              "an empty/blank reason is rejected");
        check(error_of([&] { reversals.reverse(admin, reversal::kPayment, pay, 0, "zero"); })
                  .find("must be > 0") != std::string::npos,
              "a non-positive amount is rejected");
        check(error_of([&] {
                  reversals.reverse(admin, reversal::kPayment, 999999, 10, "missing");
              }).find("no PAYMENT row") != std::string::npos,
              "an unknown payment is rejected");
        check(error_of([&] {
                  reversals.reverse(admin, "NOT_A_TYPE", pay, 10, "bad type");
              }).find("unknown entity_type") != std::string::npos,
              "an unknown entity type is rejected");

        // One reversal of 300.
        const std::int64_t rev = reversals.reverse(admin, reversal::kPayment, pay, 300,
                                                   "cashier miscounted");
        check(rev > 0, "a 300 reversal is recorded");
        check(reversals.reversed_total(reversal::kPayment, pay) == 300,
              "reversed_total reads 300");
        check(scalar(db, "SELECT amount_cents FROM payments WHERE id=" + std::to_string(pay)) == 1000,
              "the original payment row is untouched");
        {
            const auto nul = reversals.list_for(reversal::kPayment, pay);
            check(nul.size() == 1 && nul[0].reason == "cashier miscounted" &&
                      nul[0].reversed_by_username == "admin" && !nul[0].created_at.empty(),
                  "the reversal records the reason, who and when (read path)");
        }
        check(scalar(db, "SELECT COUNT(*) FROM audit_logs WHERE action_type='PAYMENT_REVERSED' "
                         "AND entity_id=" + std::to_string(pay) + " "
                         "AND json_extract(details_json, '$.reversal_id')=" +
                         std::to_string(rev)) == 1,
              "the reversal is audited with its id");
        check(scalar(db, "SELECT COUNT(*) FROM sync_queue WHERE entity_type='reversal' "
                         "AND entity_id=" + std::to_string(rev)) == 1,
              "the reversal has a sync_queue row");

        // Over the cap (300 + 701 > 1000) and two partials that exactly hit.
        check(error_of([&] { reversals.reverse(admin, reversal::kPayment, pay, 701, "too much"); })
                  .find("over-reverse rejected") != std::string::npos,
              "an over-reverse is rejected");
        // 300 is already reversed, so 700 remains; two partials of 400 + 300
        // exactly exhaust the original.
        reversals.reverse(admin, reversal::kPayment, pay, 400, "second part");
        reversals.reverse(admin, reversal::kPayment, pay, 300, "final part");
        check(reversals.reversed_total(reversal::kPayment, pay) == 1000,
              "three partials summing exactly to the original are accepted");
        check(error_of([&] { reversals.reverse(admin, reversal::kPayment, pay, 1, "one more"); })
                  .find("over-reverse rejected") != std::string::npos,
              "a reversal after reaching the original is rejected");
        {
            const auto all = reversals.list_for(reversal::kPayment, pay);
            check(all.size() == 3, "all three reversals are listed for the payment");
            check(scalar(db, "SELECT COUNT(*) FROM payments WHERE id=" + std::to_string(pay)) == 1,
                  "the original payment is still listed after full reversal");
        }

        // Net receipts: Gross 1000, Reversals 1000, Net 0.
        {
            DayReceipts after = reports.day_receipts(today);
            check(after.gross_cents == 1000 && after.reversal_cents == 1000 &&
                      after.net_cents == 0,
                  "net = gross - reversals (1000 - 1000 = 0)");
            check(after.reversal_cents > 0, "reversals are reported as a positive figure");
        }

        // A second payment reversed partially: Gross 2000, Reversals 1100, Net 900.
        const std::int64_t pay2 = record_inbound(db, cashier, 1000);
        reversals.reverse(admin, reversal::kPayment, pay2, 100, "partial");
        {
            DayReceipts mixed = reports.day_receipts(today);
            check(mixed.gross_cents == 2000 && mixed.reversal_cents == 1100 &&
                      mixed.net_cents == 900,
                  "mixed day: Gross 2000, Reversals 1100, Net 900");
            check(reports.day_receipts("2000-01-01").reversal_cents == 0,
                  "a day with no reversals nets zero reversals");
        }

        // The reversal constraint rejects a zero amount at the schema level too.
        check(error_of([&] {
                  db.exec("INSERT INTO reversals (entity_type, entity_id, amount_cents, "
                          "reversed_by_id) VALUES ('PAYMENT', " + std::to_string(pay) + ", 1, 1)");
              }).find("NOT NULL constraint failed: reversals.reason") != std::string::npos,
              "the schema rejects a reversal without a reason");

        // A reversal of a non-payment entity type reads its own table.
        check(error_of([&] {
                  reversals.reverse(admin, reversal::kCustomerPayment, pay, 10, "wrong table");
              }).find("no CUSTOMER_PAYMENT row") != std::string::npos,
              "CUSTOMER_PAYMENT resolves against customer_ledger, not payments");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 15 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
