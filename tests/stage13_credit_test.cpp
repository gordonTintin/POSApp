// Stage 16 verification: customer credit accounts (credit_customer_id design).
//
// Decisions under test:
//   * charge to account records sales.credit_customer_id, keeps tender_type
//     'CASH', writes no payments row, sets tendered = grand_total, change 0;
//   * credit_limit_cents = 0 means no credit allowed;
//   * a customer payment writes customer_ledger PAYMENT + an inbound payments
//     row linked by payments.customer_payment_id; reversing it nets the cash
//     back out and writes a compensating ledger entry;
//   * day_receipts() keeps three figures and is unchanged for a day without
//     credit sales; credit_sales_summary() reports the on-account figure.
//
// Run from the repository root:
//   out\build\x64-debug\stage13_credit_test.exe
#include <cstdio>
#include <functional>
#include <string>

#include "core/BusinessDay.h"
#include "core/Sha256.h"
#include "core/Timestamps.h"
#include "db/DatabaseManager.h"
#include "db/CustomerRepository.h"
#include "db/SettingsRepository.h"
#include "db/ShopSettings.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/PaymentRepository.h"
#include "db/ProductRepository.h"
#include "db/ReportsRepository.h"
#include "db/ReversalRepository.h"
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

SaleInput cash_sale(std::int64_t cashier, std::int64_t product, std::int64_t location_id) {
    SaleInput in;
    in.cashier_id = cashier;
    in.tender_type = "CASH";
    in.tendered_amount = 1000;   // 1000 per unit, no tax
    in.location_id = location_id;
    in.lines.push_back({product, 1, 0, 0});
    return in;
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 16: customer credit --\n");
        const std::string db_path = "tests/stage13_credit.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        check(Migrator::target_version() >= 10, "migration reaches v10 or later");
        check(db.has_column("sales", "credit_customer_id"),
              "sales.credit_customer_id exists (additive column)");
        check(db.has_column("payments", "customer_payment_id"),
              "payments.customer_payment_id exists (additive column)");
        check(scalar(db, "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='sales'") == 1,
              "the sales table was not rebuilt (one sales table)");

        UserRepository users(db);
        ProductRepository products(db);
        SalesRepository sales(db);
        CustomerRepository customers(db);
        ReversalRepository reversals(db);
        ReportsRepository reports(db);
        const std::int64_t main_id = LocationRepository(db).main_location_id();

        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        const std::int64_t cashier = users.create_user(admin, "clerk", "4321", "Cashier");
        // Stage 21 close-out (Bucket A): day_receipts()/credit_sales_summary()
        // resolve the BUSINESS day (configured timezone, machine local by
        // default), not the UTC calendar date — between 00:00 and 03:00 EAT
        // iso_today() is the previous UTC date.
        const std::string today = pos::core::today_business_date(
            pos::settings::ShopSettings(SettingsRepository(db)).business_timezone());

        // A product at 1000 with no tax keeps the arithmetic obvious.
        pos::core::ElectricalProductInput p;
        p.sku = "LMP-1"; p.name = "Lamp";
        p.cost_price_cents = 500; p.selling_price_cents = 1000; p.tax_rate_bps = 0;
        const std::int64_t pid = products.create_electrical(admin, p, 100);

        // --- a cash-only day: day_receipts is exactly as before Stage 16 ----
        {
            const SaleOutput cash = sales.record_sale(cash_sale(cashier, pid, main_id));
            const DayReceipts r = reports.day_receipts(today);
            check(cash.grand_total == 1000, "fixture: a cash sale of 1000");
            check(r.sale_driven_cents == 1000 && r.standalone_cents == 0 &&
                      r.gross_cents == 1000 && r.reversal_cents == 0 && r.net_cents == 1000,
                  "day_receipts keeps its five fields and values (no credit sales yet)");
            check(reports.credit_sales_summary(today).sale_count == 0 &&
                      reports.credit_sales_summary(today).total_cents == 0,
                  "credit_sales_summary is zero when nothing was charged");
        }

        // --- customers ------------------------------------------------------
        CustomerInput ci;
        ci.name = "Jane Doe";
        ci.credit_limit_cents = 5000;
        const std::int64_t jane = customers.create(admin, ci);
        ci.name = "No Credit";
        ci.credit_limit_cents = 0;
        const std::int64_t no_credit = customers.create(admin, ci);
        ci.name = "Gone";
        ci.credit_limit_cents = 5000;
        const std::int64_t inactive = customers.create(admin, ci);
        db.exec("UPDATE customers SET is_active = 0 WHERE id = " + std::to_string(inactive));
        check(jane > 0 && no_credit > 0 && inactive > 0, "three customers created");

        // --- charge to account ---------------------------------------------
        SaleInput credit = cash_sale(cashier, pid, main_id);
        credit.credit_customer_id = jane;
        credit.location_id = main_id;
        credit.location_id = main_id;
        const SaleOutput charge = sales.record_sale(credit);
        check(charge.grand_total == 1000, "fixture: the charge totals 1000");

        int cid = -1, tt_cash = 0, tendered = 0, change = 0;
        {
            Stmt q(db, "SELECT credit_customer_id, tender_type = 'CASH', tendered_amount_cents, "
                       "change_due_cents FROM sales WHERE id = ?1");
            q.bind(1, charge.sale_id);
            if (q.step()) {
                cid = static_cast<int>(q.col_i64(0));
                tt_cash = static_cast<int>(q.col_i64(1));
                tendered = static_cast<int>(q.col_i64(2));
                change = static_cast<int>(q.col_i64(3));
            }
        }
        check(cid == static_cast<int>(jane), "the sale carries credit_customer_id");
        check(tt_cash == 1, "the stored tender_type stays 'CASH'");
        check(tendered == 1000 && change == 0, "tendered is grand_total and change is 0");
        check(scalar(db, "SELECT COUNT(*) FROM payments WHERE reference_id=" +
                         std::to_string(charge.sale_id)) == 0,
              "a credit sale writes no payments row");
        check(customers.balance_of(jane) == 1000, "Jane now owes 1000");
        {
            const DayReceipts r = reports.day_receipts(today);
            check(r.gross_cents == 1000 && r.net_cents == 1000,
                  "charge-to-account does not change cash (still the one cash sale)");
            check(reports.credit_sales_summary(today).sale_count == 1 &&
                      reports.credit_sales_summary(today).total_cents == 1000,
                  "credit_sales_summary reports 1 sale / 1000 on account");
        }

        // --- rejected charges -------------------------------------------------
        {
            const std::string over = error_of([&] {
                SaleInput s = cash_sale(cashier, pid, main_id);
                s.credit_customer_id = jane;
                s.lines[0].quantity = 5;    // 5000 on top of 1000 > 5000 limit
                s.tendered_amount = 5000;   // enough cash so the credit check is reached
                s.location_id = main_id;
                s.location_id = main_id;
                sales.record_sale(s);
            });
            check(over.find("credit limit exceeded") != std::string::npos,
                  "over-limit charge rejected with a clear message");

            const std::string zero = error_of([&] {
                SaleInput s = cash_sale(cashier, pid, main_id);
                s.credit_customer_id = no_credit;
                sales.record_sale(s);
            });
            check(zero.find("credit limit exceeded") != std::string::npos &&
                      zero.find("no credit allowed") != std::string::npos,
                  "credit_limit = 0 customer rejected (no credit allowed)");

            const std::string off = error_of([&] {
                SaleInput s = cash_sale(cashier, pid, main_id);
                s.credit_customer_id = inactive;
                sales.record_sale(s);
            });
            check(off.find("customer is inactive") != std::string::npos,
                  "inactive customer rejected");

            check(customers.balance_of(jane) == 1000 &&
                      scalar(db, "SELECT COUNT(*) FROM sales") == 2 &&
                      scalar(db, "SELECT COUNT(*) FROM customer_ledger") == 1,
                  "the rejected charges wrote nothing");
        }

        // --- pay, then reverse ------------------------------------------------
        const std::int64_t pay_entry = customers.record_payment(cashier, jane, 600, "CASH", "R1");
        check(pay_entry > 0 && customers.balance_of(jane) == 400,
              "paying 600 reduces the balance to 400");
        {
            const SaleOutput extra = sales.record_sale(cash_sale(cashier, pid, main_id));
            (void)extra;
        }
        // One cash sale at the start + one cash sale now = 2000 cash, plus 600 paid.
        {
            const DayReceipts r = reports.day_receipts(today);
            check(r.gross_cents == 2600 && r.net_cents == 2600,
                  "the account payment counts as cash (gross 2600)");
        }
        check(scalar(db, "SELECT COUNT(*) FROM payments WHERE customer_payment_id=" +
                         std::to_string(pay_entry) + " AND amount_cents=600") == 1,
              "the payment wrote an inbound payments row linked to the ledger entry");

        // CustomerRepository::reverse_payment is the entry point: it writes the
        // shared reversals row AND the compensating ledger entry.
        const std::int64_t reversal_id =
            customers.reverse_payment(admin, pay_entry, 600, "paid twice");
        check(reversal_id > 0 &&
                  reversals.reversed_total(reversal::kCustomerPayment, pay_entry) == 600,
              "the customer payment is reversed in the shared reversals table");
        {
            // cash: 1000 cash sale + 1000 cash sale + 600 payment - 600 reversal.
            const DayReceipts r = reports.day_receipts(today);
            check(r.gross_cents == 2600 && r.reversal_cents == 600 && r.net_cents == 2000,
                  "reversal nets the cash back out: gross 2600, reversals 600, net 2000");
        }
        {
            std::int64_t sum = 0;
            for (const auto& l : customers.ledger(jane)) sum += l.amount_cents;
            check(customers.balance_of(jane) == 1000,
                  "the compensating entry restores the balance to 1000");
            check(sum == customers.balance_of(jane),
                  "SUM(customer_ledger) still equals the balance");
            const auto rows = customers.ledger(jane);
            bool saw_reversed = false;
            for (const auto& l : rows)
                if (l.kind == "PAYMENT" && l.reversed_cents == 600) saw_reversed = true;
            check(saw_reversed, "the ledger view shows the reversed amount");
        }
        check(scalar(db, "SELECT COUNT(*) FROM reversals WHERE entity_type='CUSTOMER_PAYMENT' "
                         "AND entity_id=" + std::to_string(pay_entry) +
                         " AND reason='paid twice'") == 1,
              "the reversal reason is stored and readable");
        check(scalar(db, "SELECT COUNT(*) FROM payments") == 3,
              "the original payment row is still listed (no delete)");

        // Over-reverse of the same payment is rejected.
        check(error_of([&] {
                  customers.reverse_payment(admin, pay_entry, 1, "again");
              }).find("over-reverse") != std::string::npos,
              "over-reverse of a customer payment rejected");
        check(error_of([&] {
                  customers.reverse_payment(admin, pay_entry, 100, " ");
              }).find("reason is required") != std::string::npos,
              "an empty reversal reason is rejected at the customer layer too");

        // --- voiding a credit sale restores the balance ---------------------
        sales.void_sale(charge.sale_id, admin, "returned");
        check(customers.balance_of(jane) == 0, "voiding the credit sale clears the charge");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 16 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
