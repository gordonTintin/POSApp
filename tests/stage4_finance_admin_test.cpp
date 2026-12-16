// Stage 4 verification: payments, expenses, due reminders, user management and
// app settings.
//
// Every scenario runs on its own freshly migrated database. In addition to the
// happy paths, each repository is checked for:
//   * authorization denial (Cashier vs Manager)
//   * validation errors leaving zero rows
//   * audit_logs <-> sync_queue linkage (audit_id, entity_type, entity_key)
//   * rollback with no partial rows when a write fails mid-transaction
//
// Run from the repository root:
//   out\build\x64-debug\stage4_finance_admin_test.exe
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/BusinessDay.h"
#include "core/Credentials.h"
#include "core/Sha256.h"
#include "core/Timestamps.h"
#include "db/ShopSettings.h"
#include "db/Authz.h"
#include "db/DatabaseManager.h"
#include "db/DueReminderRepository.h"
#include "db/ExpenseRepository.h"
#include "db/Migration.h"
#include "db/PaymentRepository.h"
#include "db/SettingsRepository.h"
#include "db/Stmt.h"
#include "db/SupplierRepository.h"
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
    SupplierRepository suppliers;
    PaymentRepository payments;
    ExpenseRepository expenses;
    DueReminderRepository reminders;
    SettingsRepository settings;
    std::int64_t cashier_id = 0;
    // Baselines captured after the fixture's own setup write, so scenarios
    // compare against post-setup state rather than the raw seed.
    std::int64_t base_user_audits = 0;
    std::int64_t base_user_outbox = 0;

    explicit Fixture(const std::string& name)
        : path("tests/stage4_" + name + ".db"),
          db(open(name)),
          users(db), suppliers(db), payments(db), expenses(db), reminders(db),
          settings(db) {
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        cashier_id = users.create_user(1, "cashier", "1234", "Cashier");
        base_user_audits = db.scalar_int("SELECT COUNT(*) FROM audit_logs");
        base_user_outbox = db.scalar_int("SELECT COUNT(*) FROM sync_queue");
    }
    ~Fixture() { remove_db(path); }

    static std::string open(const std::string& name) {
        const std::string p = "tests/stage4_" + name + ".db";
        remove_db(p);
        return p;
    }

    std::int64_t scalar(const std::string& sql) { return db.scalar_int(sql); }
    std::int64_t audit(const std::string& action) {
        return db.scalar_int("SELECT COUNT(*) FROM audit_logs WHERE action_type='" + action + "'");
    }
    std::int64_t outbox() { return db.scalar_int("SELECT COUNT(*) FROM sync_queue"); }

    // A completed sale to attach a customer payment to, created with explicit
    // amounts so the fixture does not depend on seeded products.
    std::int64_t new_sale() {
        // The cashier here was created by this fixture (id 2); use it so the
        // fixture never depends on seeded users either.
        db.exec("INSERT INTO sales (receipt_no, cashier_id, subtotal_cents, discount_total_cents, "
                "tax_total_cents, grand_total_cents, tender_type) "
                "VALUES ('RCP-STAGE4', " + std::to_string(cashier_id) + ", 1000, 0, 0, 1000, 'CASH')");
        return db.scalar_int("SELECT id FROM sales WHERE receipt_no='RCP-STAGE4'");
    }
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

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.rfind(prefix, 0) == 0;
}

// audit row with this action is linked, one-to-one, to an outbox row.
bool linked(Fixture& f, const std::string& action, const std::string& entity_type,
            std::int64_t entity_id) {
    return f.scalar("SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                    "WHERE a.action_type='" + action + "' AND a.entity_type='" + entity_type +
                    "' AND a.entity_id=" + std::to_string(entity_id) +
                    " AND q.entity_type='" + entity_type +
                    "' AND q.entity_id=" + std::to_string(entity_id)) == 1;
}

std::int64_t new_supplier(Fixture& f, const std::string& name) {
    SupplierInput s;
    s.name = name;
    return f.suppliers.create(1, s);
}

} // namespace

// ---------------------------------------------------------------------------
// 1. Payments
// ---------------------------------------------------------------------------
static void test_payments() {
    std::printf("\n-- payments --\n");
    Fixture f("payments");

    // A cashier may record an inbound customer payment against a sale.
    PaymentInput in;
    in.direction      = "INBOUND_CUSTOMER";
    in.reference_type = "SALE";
    in.amount_cents   = 2500;
    in.method         = "CASH";
    in.reference_id   = f.new_sale();
    check(in.reference_id > 0, "fixture sale available");

    const std::int64_t pay = f.payments.record(f.cashier_id, in);
    check(pay > 0, "cashier records an inbound payment");
    check(f.audit("PAYMENT_RECORDED") == 1, "payment writes a PAYMENT_RECORDED audit row");
    check(linked(f, "PAYMENT_RECORDED", "payment", pay), "payment audit and outbox rows are linked");
    check(f.payments.find_by_id(pay)->recorded_by_username == "cashier",
          "payment records the acting user");
    // Stage 21 close-out (Bucket A): the single-day queries resolve the BUSINESS
    // day (configured timezone, machine local by default), not the UTC calendar
    // date — between 00:00 and 03:00 EAT iso_today() is the previous UTC date.
    const std::string biz_today = pos::core::today_business_date(
        pos::settings::ShopSettings(f.settings).business_timezone());
    check(f.payments.list(biz_today, 10).size() == 1,
          "payment is listed for today");

    // Outbound payments are manager-only.
    const std::int64_t sup = new_supplier(f, "Volt Traders");
    f.db.exec("UPDATE suppliers SET balance_due_cents = 100000 WHERE id=" + std::to_string(sup));
    PaymentInput outbound;
    outbound.direction      = "OUTBOUND_SUPPLIER";
    outbound.reference_type = "SUPPLIER_BILL";
    outbound.reference_id   = sup;
    outbound.amount_cents   = 40000;
    outbound.method         = "BANK_TRANSFER";

    check(starts_with(error_of([&] { f.payments.record(f.cashier_id, outbound); }),
                      "payment.record: OUTBOUND_SUPPLIER requires Manager role"),
          "cashier cannot pay a supplier");
    check(f.scalar("SELECT balance_due_cents FROM suppliers WHERE id=" + std::to_string(sup)) == 100000,
          "denied outbound payment left the supplier balance unchanged");

    const std::int64_t out_pay = f.payments.record(1, outbound);
    check(out_pay > 0, "manager records an outbound supplier payment");
    check(f.scalar("SELECT balance_due_cents FROM suppliers WHERE id=" + std::to_string(sup)) == 60000,
          "outbound payment reduces suppliers.balance_due_cents");

    const std::int64_t audit_before = f.audit("PAYMENT_RECORDED");
    const std::int64_t outbox_before = f.outbox();

    auto reject = [&](PaymentInput p, const std::string& fragment, const std::string& label) {
        const std::string err = error_of([&] { f.payments.record(1, p); });
        check(err.find(fragment) != std::string::npos, label + " (" + err + ")");
    };
    PaymentInput bad = in;
    bad.amount_cents = 0;
    reject(bad, "amount_cents must be > 0", "zero payment rejected");
    bad = in;
    bad.amount_cents = -5;
    reject(bad, "amount_cents must be > 0", "negative payment rejected");
    bad = in;
    bad.method = "CHEQUE";
    reject(bad, "unknown method 'CHEQUE'", "unknown method rejected");
    bad = in;
    bad.direction = "SIDEWAYS";
    reject(bad, "unknown direction 'SIDEWAYS'", "unknown direction rejected");
    bad = in;
    bad.reference_id = 999999;
    reject(bad, "unknown sale id=999999", "unknown sale rejected");
    PaymentInput wrong_way = in;
    wrong_way.direction = "OUTBOUND_SUPPLIER";
    reject(wrong_way, "SALE must be INBOUND_CUSTOMER", "direction/reference mismatch rejected");
    PaymentInput overpay = outbound;
    overpay.amount_cents = 200000;
    overpay.reference_id = sup;
    reject(overpay, "exceeds the supplier balance", "overpaying a supplier is rejected");
    PaymentInput no_ref = in;
    no_ref.reference_id = 0;
    check(f.payments.record(f.cashier_id, no_ref) > 0, "unlinked payment is allowed");
    check(f.audit("PAYMENT_RECORDED") == audit_before + 1 &&
              f.outbox() == outbox_before + 1,
          "exactly one payment row was added by the valid call");
}

// ---------------------------------------------------------------------------
// 2. Due reminders (+ paying them down through PaymentRepository)
// ---------------------------------------------------------------------------
static void test_due_reminders() {
    std::printf("\n-- due reminders --\n");
    Fixture f("due");

    const std::int64_t sup = new_supplier(f, "Cable House");

    DueReminderInput in;
    in.party_type         = "SUPPLIER";
    in.party_name         = "Cable House";
    in.supplier_id        = sup;
    in.reference_code     = "INV-001";
    in.total_amount_cents = 50000;
    in.due_date           = "2026-01-15";

    check(starts_with(error_of([&] { f.reminders.create(f.cashier_id, in); }),
                      "due_reminder.create:"),
          "cashier cannot create a due reminder");

    const std::int64_t due = f.reminders.create(1, in);
    check(due > 0, "manager creates a due reminder");
    const auto created = f.reminders.find_by_id(due);
    check(created->status == "PENDING" && created->balance_due_cents == 50000,
          "reminder starts PENDING with the full balance");
    check(linked(f, "DUE_REMINDER_CREATED", "due_reminder", due),
          "reminder audit and outbox rows are linked");

    DueReminderInput bad = in;
    bad.total_amount_cents = 0;
    check(error_of([&] { f.reminders.create(1, bad); }).find("total_amount_cents must be > 0") !=
              std::string::npos,
          "zero-amount reminder rejected");
    bad = in;
    bad.due_date = "2026-02-30";
    check(error_of([&] { f.reminders.create(1, bad); }).find("invalid due_date") !=
              std::string::npos,
          "impossible due date rejected");
    bad = in;
    bad.supplier_id = 0;
    check(error_of([&] { f.reminders.create(1, bad); }).find("need a supplier_id") !=
              std::string::npos,
          "supplier reminder without a supplier rejected");
    DueReminderInput customer = in;
    customer.party_type = "CUSTOMER";
    customer.party_name = "Jane Doe";
    customer.supplier_id = sup;
    check(error_of([&] { f.reminders.create(1, customer); }).find(
              "cannot link a supplier") != std::string::npos,
          "customer reminder linked to a supplier rejected");

    // Partial payment, then the rest -> PAID.
    PaymentInput part;
    part.direction      = "INBOUND_CUSTOMER";
    part.reference_type = "DUE_REMINDER";
    part.reference_id   = due;
    part.amount_cents   = 20000;
    part.method         = "CASH";
    f.payments.record(f.cashier_id, part);
    check(f.reminders.find_by_id(due)->balance_due_cents == 30000,
          "partial payment reduces the reminder balance");
    part.amount_cents = 30000;
    f.payments.record(f.cashier_id, part);
    const auto paid = f.reminders.find_by_id(due);
    check(paid->balance_due_cents == 0 && paid->status == "PAID",
          "final payment closes the reminder as PAID");
    check(starts_with(error_of([&] { f.payments.record(f.cashier_id, part); }),
                      "payment_repository:"),
          "paying a closed reminder is rejected");

    // Overdue sweep.
    DueReminderInput late = in;
    late.reference_code = "INV-002";
    late.due_date       = "2020-01-01";
    const std::int64_t late_id = f.reminders.create(1, late);
    const std::int64_t outbox_before = f.outbox();
    const int moved = f.reminders.mark_overdue(1, pos::core::iso_today());
    check(moved == 1, "mark_overdue transitions exactly the past-due reminder");
    check(f.reminders.find_by_id(late_id)->status == "OVERDUE", "past-due reminder is OVERDUE");
    check(f.audit("DUE_REMINDERS_MARKED_OVERDUE") == 1,
          "overdue sweep writes one summary audit row");
    check(f.outbox() == outbox_before + 1, "overdue sweep enqueues one outbox row");
    check(f.reminders.mark_overdue(1, pos::core::iso_today()) == 0,
          "overdue sweep is idempotent");
    check(starts_with(error_of([&] { f.reminders.mark_overdue(f.cashier_id,
                                                               pos::core::iso_today()); }),
                      "due_reminder.mark_overdue:"),
          "cashier cannot run the overdue sweep");
    bool open_ok = true;
    for (const auto& r : f.reminders.open(pos::core::iso_today()))
        if (r.status == "PAID") open_ok = false;
    check(open_ok, "open() excludes paid reminders");

    // --- last-active-manager protection -------------------------------------
    // A second Manager can be created and deactivated freely while admin (the
    // only active Manager) remains.
    const std::int64_t m2 = f.users.create_user(1, "manager2", "2345", "Manager");
    check(m2 > 0, "a second active Manager can be created");
    f.users.set_active(1, m2, false);
    check(!f.users.find_by_id(m2)->is_active, "deactivating a non-last Manager is allowed");

    // Two active Managers: demoting one is allowed because the other remains.
    const std::int64_t m3 = f.users.create_user(1, "manager3", "3456", "Manager");
    f.users.update_user(m3, 1, "admin", "Cashier");
    check(f.users.find_by_id(1)->role == "Cashier",
          "demoting a Manager is allowed while another active Manager remains");

    // manager3 is now the only active Manager: it must not be able to demote
    // or deactivate itself, or nobody could authorise anything again.
    check(f.users.find_by_id(m3)->is_manager(), "fixture: manager3 is the only active Manager");
    check(error_of([&] { f.users.update_user(m3, m3, "manager3", "Cashier"); }).find(
              "would leave no active Manager") != std::string::npos,
          "the last active Manager cannot demote itself");
    check(error_of([&] { f.users.set_active(m3, m3, false); }).find(
              "would leave no active Manager") != std::string::npos,
          "the last active Manager cannot deactivate itself");
    check(f.users.find_by_id(m3)->role == "Manager" && f.users.find_by_id(m3)->is_active,
          "manager3 unchanged after the refusals");
}

// ---------------------------------------------------------------------------
// 3. Expenses
// ---------------------------------------------------------------------------
static void test_expenses() {
    std::printf("\n-- expenses --\n");
    Fixture f("expenses");

    ExpenseInput in;
    in.category     = "Rent";
    in.title        = "November rent";
    in.amount_cents = 150000;
    in.method       = "BANK_TRANSFER";
    in.payee        = "Landlord";
    in.expense_date = "2026-11-01";

    check(starts_with(error_of([&] { f.expenses.record(f.cashier_id, in); }),
                      "expense.record:"),
          "cashier cannot record an expense");

    const std::int64_t rent = f.expenses.record(1, in);
    check(rent > 0, "manager records an expense");
    check(f.audit("EXPENSE_RECORDED") == 1, "expense writes an EXPENSE_RECORDED audit row");
    check(linked(f, "EXPENSE_RECORDED", "expense", rent), "expense audit and outbox rows are linked");

    ExpenseInput fuel = in;
    fuel.category     = "Transport";
    fuel.title        = "Delivery fuel";
    fuel.amount_cents = 5000;
    fuel.expense_date = "";
    f.expenses.record(1, fuel);
    check(f.expenses.list("2026-11-01", "2026-11-30").size() == 1,
          "date range filters expenses");
    // ExpenseRepository::record() defaults a blank expense_date to the business
    // day (Stage 20) — query the same business-day boundary, not UTC iso_today().
    const std::string expense_biz_today = pos::core::today_business_date(
        pos::settings::ShopSettings(f.settings).business_timezone());
    check(f.expenses.list(expense_biz_today, expense_biz_today).size() == 1,
          "expense_date defaults to today");
    check(f.expenses.total_cents("2026-11-01", "2026-11-30") == 150000, "month total is exact");
    const auto totals = f.expenses.totals_by_category("2026-11-01", "2026-11-30");
    check(totals.size() == 1 && totals[0].category == "Rent" && totals[0].total_cents == 150000,
          "totals group by category");

    const std::int64_t audit_before = f.audit("EXPENSE_RECORDED");
    auto reject = [&](ExpenseInput e, const std::string& fragment, const std::string& label) {
        check(error_of([&] { f.expenses.record(1, e); }).find(fragment) != std::string::npos, label);
    };
    ExpenseInput bad = in;
    bad.title = "   ";
    reject(bad, "title must not be empty", "blank title rejected");
    bad = in;
    bad.category = "";
    reject(bad, "category must not be empty", "blank category rejected");
    bad = in;
    bad.amount_cents = 0;
    reject(bad, "amount_cents must be > 0", "zero amount rejected");
    bad = in;
    bad.method = "CHEQUE";
    reject(bad, "unknown method 'CHEQUE'", "unknown method rejected");
    bad = in;
    bad.expense_date = "01/11/2026";
    reject(bad, "invalid expense_date", "malformed date rejected");
    check(f.audit("EXPENSE_RECORDED") == audit_before, "rejected expenses wrote no audit rows");
}

// ---------------------------------------------------------------------------
// 4. Users
// ---------------------------------------------------------------------------
static void test_users() {
    std::printf("\n-- users --\n");
    Fixture f("users");

    check(starts_with(error_of([&] { f.users.create_user(f.cashier_id, "boss", "1234", "Manager"); }),
                      "user.create:"),
          "cashier cannot create users");

    const std::int64_t clerk = f.users.create_user(1, "clerk.one", "5678", "Cashier");
    check(clerk > 0, "manager creates a user");
    const auto created = f.users.find_by_id(clerk);
    check(created->username == "clerk.one" && created->role == "Cashier" && created->is_active &&
              pos::core::is_iso_date(created->created_at.substr(0, 10)),
          "created user is active with created_at set");
    check(f.users.authenticate("clerk.one", "5678").has_value(), "new user can sign in");
    check(linked(f, "USER_CREATED", "user", clerk), "user audit and outbox rows are linked");

    check(error_of([&] { f.users.create_user(1, "clerk.one", "9012", "Cashier"); }).find(
              "already taken") != std::string::npos,
          "duplicate username rejected");
    check(error_of([&] { f.users.create_user(1, "x", "9012", "Cashier"); }).find(
              "invalid username") != std::string::npos,
          "too-short username rejected");
    check(error_of([&] { f.users.create_user(1, "bad name", "9012", "Cashier"); }).find(
              "invalid username") != std::string::npos,
          "username with spaces rejected");
    check(error_of([&] { f.users.create_user(1, "clerk.two", "12", "Cashier"); }).find(
              "PIN must be") != std::string::npos,
          "too-short PIN rejected");
    check(error_of([&] { f.users.create_user(1, "clerk.two", "1111", "Cashier"); }).find(
              "single repeated character") != std::string::npos,
          "repeated-character PIN rejected");
    check(error_of([&] { f.users.create_user(1, "clerk.two", "1234", "Owner"); }).find(
              "unknown role 'Owner'") != std::string::npos,
          "unknown role rejected");

    // Login records last_login_at and an audit row.
    f.users.record_login(clerk);
    const auto after_login = f.users.find_by_id(clerk);
    check(!after_login->last_login_at.empty(), "record_login stamps last_login_at");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                   "WHERE a.action_type='USER_LOGIN' AND a.entity_id=" + std::to_string(clerk) +
                   " AND q.entity_key='user:" + std::to_string(clerk) + ":last_login'") == 1,
          "login audit + outbox linkage");

    // Updates + last-active-manager protection.
    f.users.update_user(1, clerk, "clerk.uno", "Manager");
    check(f.users.find_by_id(clerk)->username == "clerk.uno" &&
              f.users.find_by_id(clerk)->role == "Manager",
          "update_user renames and promotes");
    check(f.users.authenticate("clerk.uno", "5678").has_value(), "renamed user can sign in");
    // clerk and admin are both Managers now, so admin may be demoted.
    f.users.update_user(clerk, 1, "admin", "Cashier");
    check(f.users.find_by_id(1)->role == "Cashier", "promotion lets an existing manager demote admin");
    f.users.update_user(clerk, 1, "admin", "Manager");   // restore for the rest of the test
    check(f.users.find_by_id(1)->role == "Manager", "admin restored to Manager");
    f.users.set_active(1, clerk, false);
    check(!f.users.authenticate("clerk.uno", "5678").has_value(),
          "deactivated user cannot sign in");
    check(f.users.list(/*include_inactive=*/false).size() >= 1, "active list still has admin");
    f.users.set_active(1, clerk, true);
    check(f.users.authenticate("clerk.uno", "5678").has_value(), "reactivated user can sign in");

    const std::int64_t audit_before = f.audit("USER_UPDATED");
    f.users.update_user(1, clerk, "clerk.uno", "Manager");
    check(f.audit("USER_UPDATED") == audit_before + 1, "each update is audited");

    // PIN rules shared with the UI.
    check(pos::core::is_valid_pin("4321") && !pos::core::is_valid_pin("123"),
          "PIN length rule");
    check(!pos::core::is_valid_pin("aaaa") && pos::core::is_valid_pin("a1b2"),
          "PIN digit rule");
}

// ---------------------------------------------------------------------------
// 5. Settings
// ---------------------------------------------------------------------------
static void test_settings() {
    std::printf("\n-- settings --\n");
    Fixture f("settings");

    check(f.settings.get_int("default_tax_bps", -1) == 0, "default_tax_bps seeded to 0");
    check(f.settings.get_text("currency_label", "?") == "$", "currency_label seeded");
    check(f.settings.get("no_such_key") == std::nullopt, "unknown key returns nothing");
    check(f.settings.get_int("shop_name", 42) == 42, "non-numeric int setting falls back");

    check(starts_with(error_of([&] { f.settings.set(f.cashier_id, "currency_label", "KSh"); }),
                      "settings.set:"),
          "cashier cannot change settings");

    const std::int64_t outbox_before = f.outbox();
    f.settings.set(1, "shop_name", "Mwangaza Electricals");
    check(f.settings.get_text("shop_name") == "Mwangaza Electricals", "text setting updated");
    check(f.audit("SETTING_UPDATED") == 1, "update writes a SETTING_UPDATED audit row");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                   "WHERE a.action_type='SETTING_UPDATED' AND a.entity_type='setting' "
                   "AND a.entity_type=q.entity_type AND a.entity_id=q.entity_id") == 1,
          "setting audit and outbox describe the same entity");
    check(f.scalar("SELECT COUNT(*) FROM sync_queue WHERE entity_type='setting' "
                   "AND entity_key='setting:shop_name' AND payload_json LIKE '%Mwangaza%'") == 1,
          "setting outbox row carries the key and value");

    f.settings.set_int(1, "default_tax_bps", 1600);
    check(f.settings.get_int("default_tax_bps", -1) == 1600, "int setting updated");
    check(f.audit("SETTING_CREATED") == 0, "existing keys are updated, not re-created");
    f.settings.set(1, "custom_key", "v1");
    check(f.audit("SETTING_CREATED") == 1, "new key is recorded as SETTING_CREATED");

    check(error_of([&] { f.settings.set_int(1, "default_tax_bps", 10001); }).find(
              "0..10000") != std::string::npos,
          "out-of-range tax rejected");
    check(error_of([&] { f.settings.set_int(1, "low_stock_threshold", -1); }).find(
              ">= 0") != std::string::npos,
          "negative low-stock threshold rejected");
    check(f.settings.get_int("default_tax_bps", -1) == 1600, "rejected writes left values intact");

    const std::int64_t audit_before = f.audit("SETTING_UPDATED");
    f.settings.set(1, "custom_key", "v1");
    check(f.audit("SETTING_UPDATED") == audit_before,
          "setting the same value is a no-op (no audit row)");

    bool keys_ok = true;
    for (const auto& k : SettingsRepository::known_keys())
        if (!f.settings.get(k)) keys_ok = false;
    check(keys_ok, "every known key is present after migration");
    check(f.outbox() >= outbox_before + 2, "settings writes go through the outbox");
}

// ---------------------------------------------------------------------------
// 6. Rollback: failures leave zero partial rows
// ---------------------------------------------------------------------------
static void test_rollback() {
    std::printf("\n-- rollback on failure --\n");
    Fixture f("rollback");

    const std::int64_t payments_before = f.scalar("SELECT COUNT(*) FROM payments");
    const std::int64_t expenses_before = f.scalar("SELECT COUNT(*) FROM expenses");
    const std::int64_t reminders_before = f.scalar("SELECT COUNT(*) FROM due_reminders");
    const std::int64_t users_before     = f.scalar("SELECT COUNT(*) FROM users");
    const std::int64_t sup = new_supplier(f, "Rollback Co");
    f.db.exec("UPDATE suppliers SET balance_due_cents = 10000 WHERE id=" + std::to_string(sup));
    // Everything above (cashier user, supplier) is setup and legitimately
    // audited; the failures below must not add anything on top of it.
    const std::int64_t audit_before  = f.scalar("SELECT COUNT(*) FROM audit_logs");
    const std::int64_t outbox_before = f.outbox();

    ExpenseInput exp;
    exp.category     = "Utilities";
    exp.title        = "Power bill";
    exp.amount_cents = 9000;
    exp.method       = "CASH";

    PaymentInput pay;
    pay.direction      = "OUTBOUND_SUPPLIER";
    pay.reference_type = "SUPPLIER_BILL";
    pay.reference_id   = sup;
    pay.amount_cents   = 4000;
    pay.method         = "CASH";

    // --- (a) audit/outbox write fails (one combined helper) -----------------
    // The outbox insert fails after the row, the supplier balance update and the
    // audit row were written, so everything must roll back:
    //  * expense: no row, no audit, no outbox
    //  * payment: no row, supplier balance unchanged, no audit, no outbox
    f.db.exec("CREATE TEMP TRIGGER fail_outbox_a BEFORE INSERT ON sync_queue "
              "BEGIN SELECT RAISE(ABORT, 'simulated outbox failure'); END;");
    bool caught = false;
    try {
        f.expenses.record(1, exp);
    } catch (const std::exception& ex) {
        caught = std::string(ex.what()).find("outbox failure") != std::string::npos;
    }
    check(caught, "expense fails when the outbox write fails");
    caught = false;
    try {
        f.payments.record(1, pay);
    } catch (const std::exception& ex) {
        caught = std::string(ex.what()).find("outbox failure") != std::string::npos;
    }
    check(caught, "payment fails when the outbox write fails");
    check(f.scalar("SELECT balance_due_cents FROM suppliers WHERE id=" + std::to_string(sup)) == 10000,
          "supplier balance change rolled back with the failed payment");
    check(f.scalar("SELECT COUNT(*) FROM payments") == payments_before &&
              f.scalar("SELECT COUNT(*) FROM expenses") == expenses_before,
          "no partial payment or expense rows");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_before,
          "audit_logs holds zero partial rows");
    check(f.outbox() == outbox_before, "sync_queue holds zero partial rows");
    check(!in_transaction(f.db), "no transaction left open after the failures");
    f.db.exec("DROP TRIGGER temp.fail_outbox_a;");

    // --- (b) audit insert itself fails: split-writer repositories -----------
    // These repositories write the row in the same transaction before the audit
    // entry, so the audit failure must roll the row back as well.
    f.db.exec("CREATE TEMP TRIGGER fail_audit BEFORE INSERT ON audit_logs "
              "BEGIN SELECT RAISE(ABORT, 'simulated audit failure'); END;");
    bool audit_fail_caught = false;
    try {
        f.payments.record(f.cashier_id, PaymentInput{"INBOUND_CUSTOMER", "DUE_REMINDER", 0, 100,
                                                     "CASH", "", ""});
    } catch (const std::exception& ex) {
        audit_fail_caught = std::string(ex.what()).find("audit failure") != std::string::npos;
    }
    check(audit_fail_caught && f.scalar("SELECT COUNT(*) FROM payments") == payments_before,
          "payment row rolled back when its audit write fails");
    audit_fail_caught = false;
    try {
        f.settings.set(1, "shop_phone", "0700");
    } catch (const std::exception&) {
        audit_fail_caught = true;
    }
    check(audit_fail_caught && f.settings.get_text("shop_phone") == "",
          "setting rolled back when its audit write fails");
    f.db.exec("DROP TRIGGER temp.fail_audit;");

    // The outbox write fails: rows and audit entries must roll back as well.
    f.db.exec("CREATE TEMP TRIGGER fail_outbox BEFORE INSERT ON sync_queue "
              "BEGIN SELECT RAISE(ABORT, 'simulated outbox failure'); END;");
    caught = false;
    try {
        f.reminders.create(1, DueReminderInput{"CUSTOMER", "Jane", 0, "R-1", 1000,
                                               "2026-03-01", ""});
    } catch (const std::exception& ex) {
        caught = std::string(ex.what()).find("outbox failure") != std::string::npos;
    }
    check(caught, "due reminder fails when the outbox write fails");
    caught = false;
    try {
        f.users.create_user(1, "ghost", "4321", "Cashier");
    } catch (const std::exception&) {
        caught = true;
    }
    check(caught, "user creation fails when the outbox write fails");
    caught = false;
    try {
        f.settings.set(1, "shop_phone", "0700");
    } catch (const std::exception&) {
        caught = true;
    }
    check(caught, "setting change fails when the outbox write fails");

    check(f.scalar("SELECT COUNT(*) FROM due_reminders") == reminders_before,
          "no partial due reminder rows");
    check(f.scalar("SELECT COUNT(*) FROM users") == users_before, "no partial user rows");
    check(f.settings.get_text("shop_phone") == "", "setting value unchanged after failed write");
    // Every unit of work in this scenario failed, so the persistent state must
    // equal the pre-scenario counts exactly.
    check(f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_before,
          "audit_logs holds zero partial rows");
    check(f.outbox() == outbox_before, "sync_queue holds zero partial rows");
    check(f.scalar("SELECT COUNT(*) FROM payments") == payments_before &&
              f.settings.get_text("shop_phone") == "",
          "payment and setting rows unchanged");
    check(!in_transaction(f.db), "no transaction left open");
    f.db.exec("DROP TRIGGER temp.fail_outbox;");

    // Everything works normally afterwards and commits exactly one new row.
    const std::int64_t audit_after_failures = f.scalar("SELECT COUNT(*) FROM audit_logs");
    const std::int64_t retry_id =
        f.reminders.create(1, DueReminderInput{"CUSTOMER", "Jane", 0, "R-1",
                                               1000, "2026-03-01", ""});
    check(retry_id > 0 && f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_after_failures + 1,
          "a clean retry after rollback commits exactly one row");
}

int main() {
    try {
        test_payments();
        test_due_reminders();
        test_expenses();
        test_users();
        test_settings();
        test_rollback();
        std::printf(g_failures == 0 ? "\nALL STAGE 4 CHECKS PASSED\n" : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
