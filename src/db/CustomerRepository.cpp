#include "CustomerRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "PaymentRepository.h"   // kPaymentMethods
#include "ReversalRepository.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

struct ValidationError : std::invalid_argument {
    explicit ValidationError(const std::string& what) : std::invalid_argument(what) {}
};

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

// reversed_cents: PAYMENT ledger rows are offset by CUSTOMER_PAYMENT reversal
// rows that point at them (reversals.entity_id == customer_ledger.id).
constexpr const char* kCustomerCols =
    "c.id, c.name, COALESCE(c.phone,''), COALESCE(c.notes,''), c.credit_limit_cents, "
    "c.is_active, c.created_at, "
    "(SELECT COALESCE(SUM(l.amount_cents),0) FROM customer_ledger l "
    " WHERE l.customer_id = c.id)";

Customer read_customer(Stmt& q) {
    Customer c;
    c.id                 = q.col_i64(0);
    c.name               = q.col_text(1);
    c.phone              = q.col_text(2);
    c.notes              = q.col_text(3);
    c.credit_limit_cents = q.col_i64(4);
    c.is_active          = q.col_i64(5) != 0;
    c.created_at         = q.col_text(6);
    c.balance_cents      = q.col_i64(7);
    return c;
}

void validate(const CustomerInput& in) {
    if (trim(in.name).empty())
        throw ValidationError("customer_repository: name must not be empty");
    if (in.credit_limit_cents < 0)
        throw ValidationError("customer_repository: credit_limit_cents must be >= 0");
}

Customer load_or_throw(DatabaseManager& db, std::int64_t id, const std::string& what) {
    Stmt q(db, std::string("SELECT ") + kCustomerCols + " FROM customers c WHERE c.id = ?1");
    q.bind(1, id);
    if (!q.step()) throw ValidationError(what + ": unknown customer id=" + std::to_string(id));
    return read_customer(q);
}

nlohmann::json customer_json(const Customer& c) {
    return nlohmann::json{
        {"id", c.id}, {"name", c.name}, {"phone", c.phone}, {"notes", c.notes},
        {"credit_limit_cents", c.credit_limit_cents}, {"is_active", c.is_active}};
}

} // namespace

// The base schema pins sales.tender_type with a CHECK that cannot be altered in
// SQLite, and rebuilding the table would cascade sale_items. An on-account sale
// therefore keeps a normal tender_type ('CASH') and is identified by the
// nullable sales.credit_customer_id instead. This function only adds columns.
void CustomerRepository::apply_credit_schema(DatabaseManager&) {
    // The additive columns (sales.credit_customer_id, payments.customer_payment_id)
    // are applied by the migrator's ColumnAddition list for v10. Kept as a named
    // hook so the migration step documents where the credit schema is applied.
}

std::vector<Customer> CustomerRepository::list(bool include_inactive) {
    std::vector<Customer> out;
    Stmt q(db_, std::string("SELECT ") + kCustomerCols + " FROM customers c " +
                   (include_inactive ? "" : "WHERE c.is_active = 1 ") + "ORDER BY c.name");
    while (q.step()) out.push_back(read_customer(q));
    return out;
}

std::optional<Customer> CustomerRepository::find_by_id(std::int64_t id) {
    Stmt q(db_, std::string("SELECT ") + kCustomerCols + " FROM customers c WHERE c.id = ?1");
    q.bind(1, id);
    if (!q.step()) return std::nullopt;
    return read_customer(q);
}

std::int64_t CustomerRepository::create(std::int64_t actor_id, const CustomerInput& in) {
    const Actor manager = require_manager(db_, actor_id, "customer.create");
    validate(in);

    Transaction tx(db_);
    Stmt ins(db_,
        "INSERT INTO customers (name, phone, notes, credit_limit_cents) "
        "VALUES (?1, NULLIF(?2,''), NULLIF(?3,''), ?4)");
    ins.bind(1, trim(in.name));
    ins.bind(2, trim(in.phone));
    ins.bind(3, trim(in.notes));
    ins.bind(4, in.credit_limit_cents);
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    const Customer created = load_or_throw(db_, id, "customer_repository: create");

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "CUSTOMER_CREATED";
    audit.entity_type  = "customer";
    audit.entity_id    = id;
    audit.details_json = nlohmann::json{
        {"name", created.name}, {"credit_limit_cents", created.credit_limit_cents}}.dump();

    OutboxEntry out;
    out.entity_type  = "customer";
    out.entity_id    = id;
    out.operation    = "CREATE";
    out.payload_json = customer_json(created).dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
    return id;
}

void CustomerRepository::update(std::int64_t actor_id, std::int64_t customer_id,
                                const CustomerInput& in) {
    const Actor manager = require_manager(db_, actor_id, "customer.update");
    validate(in);

    Transaction tx(db_);
    const Customer before = load_or_throw(db_, customer_id, "customer_repository: update");
    if (in.credit_limit_cents < before.balance_cents)
        throw ValidationError(
            "customer_repository: credit limit below the current balance (" +
            std::to_string(before.balance_cents) + " cents)");

    {
        Stmt upd(db_,
            "UPDATE customers SET name = ?2, phone = NULLIF(?3,''), notes = NULLIF(?4,''), "
            "       credit_limit_cents = ?5 WHERE id = ?1");
        upd.bind(1, customer_id);
        upd.bind(2, trim(in.name));
        upd.bind(3, trim(in.phone));
        upd.bind(4, trim(in.notes));
        upd.bind(5, in.credit_limit_cents);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("customer_repository: update affected no row");
    }

    const Customer after = load_or_throw(db_, customer_id, "customer_repository: update");

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "CUSTOMER_UPDATED";
    audit.entity_type  = "customer";
    audit.entity_id    = customer_id;
    audit.details_json = nlohmann::json{
        {"name_before", before.name}, {"name_after", after.name},
        {"limit_before", before.credit_limit_cents},
        {"limit_after", after.credit_limit_cents}}.dump();

    OutboxEntry out;
    out.entity_type  = "customer";
    out.entity_id    = customer_id;
    out.operation    = "UPDATE";
    out.payload_json = customer_json(after).dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
}

std::int64_t CustomerRepository::record_payment(std::int64_t actor_id, std::int64_t customer_id,
                                                std::int64_t amount_cents,
                                                const std::string& method,
                                                const std::string& external_ref) {
    const Actor actor = require_user(db_, actor_id, "customer.payment");
    if (amount_cents <= 0)
        throw ValidationError("customer_repository: payment amount must be > 0");
    bool valid_method = false;
    for (const char* m : kPaymentMethods) if (method == m) valid_method = true;
    if (!valid_method)
        throw ValidationError("customer_repository: unknown method '" + method + "'");

    Transaction tx(db_);
    const Customer c = load_or_throw(db_, customer_id, "customer_repository: payment");
    if (c.balance_cents <= 0)
        throw ValidationError("customer_repository: customer has no outstanding balance");
    if (amount_cents > c.balance_cents)
        throw ValidationError("customer_repository: payment exceeds the balance (" +
                              std::to_string(c.balance_cents) + " cents)");

    // 1) the ledger entry that pays the account down
    Stmt ins(db_,
        "INSERT INTO customer_ledger (customer_id, sale_id, amount_cents, kind, user_id) "
        "VALUES (?1, NULL, ?2, 'PAYMENT', ?3)");
    ins.bind(1, customer_id);
    ins.bind(2, -amount_cents);
    ins.bind(3, actor.id);
    ins.step();
    const std::int64_t ledger_id = sqlite3_last_insert_rowid(db_.raw());

    // 2) the cash actually received: a normal inbound payments row linked back to
    //    the ledger entry, so day_receipts counts it and a reversal can reach it.
    std::int64_t payment_id = 0;
    {
        Stmt pay(db_,
            "INSERT INTO payments (direction, reference_type, reference_id, amount_cents, "
            "                      method, external_ref, recorded_by, customer_payment_id) "
            "VALUES ('INBOUND_CUSTOMER', 'DUE_REMINDER', NULL, ?1, ?2, NULLIF(?3,''), ?4, ?5)");
        pay.bind(1, amount_cents);
        pay.bind(2, method);
        pay.bind(3, external_ref.empty() ? std::string() : external_ref);
        pay.bind(4, actor.id);
        pay.bind(5, ledger_id);
        pay.step();
        payment_id = sqlite3_last_insert_rowid(db_.raw());
    }

    const std::int64_t balance_after = c.balance_cents - amount_cents;

    AuditEntry audit;
    audit.user_id      = actor.id;
    audit.username     = actor.username;
    audit.action_type  = "CUSTOMER_PAYMENT_RECORDED";
    audit.entity_type  = "customer_payment";
    audit.entity_id    = ledger_id;
    audit.details_json = nlohmann::json{
        {"customer_id", customer_id}, {"customer", c.name},
        {"amount_cents", amount_cents}, {"balance_before", c.balance_cents},
        {"balance_after", balance_after}, {"method", method},
        {"payment_id", payment_id}}.dump();

    OutboxEntry out;
    out.entity_type  = "customer_payment";
    out.entity_id    = ledger_id;
    out.operation    = "CREATE";
    out.entity_key   = "customer_payment:" + std::to_string(ledger_id);
    out.payload_json = nlohmann::json{
        {"ledger_id", ledger_id}, {"customer_id", customer_id},
        {"payment_id", payment_id}, {"amount_cents", amount_cents},
        {"balance_after", balance_after}, {"method", method},
        {"recorded_by", actor.id}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
    return ledger_id;
}

std::int64_t CustomerRepository::reverse_payment(std::int64_t actor_id,
                                                 std::int64_t ledger_payment_id,
                                                 std::int64_t amount_cents,
                                                 const std::string& reason) {
    const Actor manager = require_manager(db_, actor_id, "customer.reverse_payment");
    const std::string clean_reason = trim(reason);
    if (clean_reason.empty())
        throw ValidationError("customer_repository: a reversal reason is required");
    if (amount_cents <= 0)
        throw ValidationError("customer_repository: reversal amount must be > 0");

    Transaction tx(db_);

    // The payment row being reversed: must exist, be a PAYMENT, and belong to a
    // customer.
    std::int64_t customer_id = 0;
    {
        Stmt q(db_,
            "SELECT customer_id, amount_cents, kind FROM customer_ledger WHERE id = ?1");
        q.bind(1, ledger_payment_id);
        if (!q.step())
            throw ValidationError("customer_repository: unknown customer payment id=" +
                                  std::to_string(ledger_payment_id));
        if (q.col_text(2) != "PAYMENT")
            throw ValidationError("customer_repository: only PAYMENT rows can be reversed");
        customer_id = q.col_i64(0);
        const std::int64_t paid = -q.col_i64(1);   // PAYMENT rows are negative
        // Read the reversals total inside this transaction: the shared reverse()
        // opens its own nested savepoint and its over-reverse check must see
        // exactly the rows that exist now.
        const std::int64_t already = ReversalRepository(db_).reversed_total(
            reversal::kCustomerPayment, ledger_payment_id);
        if (already + amount_cents > paid)
            throw ValidationError("customer_repository: over-reverse rejected (" +
                                  std::to_string(already) + " reversed of " +
                                  std::to_string(paid) + ")");
    }

    // 1) shared reversals row. Its own empty-reason and over-reverse checks run
    //    inside its savepoint and must see the pre-reversal totals, so it is
    //    written before the compensating entry exists.
    const std::int64_t reversal_id = ReversalRepository(db_).reverse(
        actor_id, reversal::kCustomerPayment, ledger_payment_id, amount_cents, clean_reason);

    // 2) compensating ledger entry: the customer owes the reversed amount again.
    //    Either step failing rolls the other back (same outer transaction).
    Stmt comp(db_,
        "INSERT INTO customer_ledger (customer_id, sale_id, amount_cents, kind, user_id) "
        "VALUES (?1, NULL, ?2, 'CHARGE', ?3)");
    comp.bind(1, customer_id);
    comp.bind(2, amount_cents);
    comp.bind(3, manager.id);
    comp.step();
    const std::int64_t compensating_id = sqlite3_last_insert_rowid(db_.raw());

    // 3) remove the linked cash row's effect. The payments row is immutable, so it
    //    is not deleted here; day_receipts() withholds CUSTOMER_PAYMENT-reversed
    //    amounts, and we record the link for the sync worker.
    std::int64_t payment_id = 0;
    {
        Stmt q(db_, "SELECT COALESCE(id,0) FROM payments WHERE customer_payment_id = ?1 LIMIT 1");
        q.bind(1, ledger_payment_id);
        if (q.step()) payment_id = q.col_i64(0);
    }

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "CUSTOMER_PAYMENT_REVERSED";
    audit.entity_type  = "customer_payment";
    audit.entity_id    = ledger_payment_id;
    audit.details_json = nlohmann::json{
        {"reversal_id", reversal_id}, {"compensating_ledger_id", compensating_id},
        {"payment_id", payment_id}, {"customer_id", customer_id},
        {"amount_cents", amount_cents}, {"reason", clean_reason}}.dump();

    OutboxEntry out;
    out.entity_type  = "customer_ledger";
    out.entity_id    = compensating_id;
    out.operation    = "CREATE";
    out.entity_key   = "customer_ledger:" + std::to_string(compensating_id);
    out.payload_json = nlohmann::json{
        {"ledger_id", compensating_id}, {"customer_id", customer_id},
        {"amount_cents", amount_cents}, {"kind", "CHARGE"},
        {"reason", clean_reason}, {"reversed_payment_id", ledger_payment_id}}.dump();

    enqueue_outbox(db_, out);
    tx.commit();
    return reversal_id;
}

std::vector<CustomerLedgerRow> CustomerRepository::ledger(std::int64_t customer_id, int limit) {
    std::vector<CustomerLedgerRow> out;
    if (limit <= 0) limit = 500;
    Stmt q(db_,
        "SELECT l.id, l.customer_id, COALESCE(l.sale_id,0), l.amount_cents, l.kind, l.user_id, "
        "       COALESCE(u.username,''), l.created_at, "
        "       (SELECT COALESCE(SUM(r.amount_cents),0) FROM reversals r "
        "         WHERE r.entity_type='CUSTOMER_PAYMENT' AND r.entity_id=l.id) "
        "FROM customer_ledger l LEFT JOIN users u ON u.id = l.user_id "
        "WHERE l.customer_id = ?1 ORDER BY l.id DESC LIMIT ?2");
    q.bind(1, customer_id);
    q.bind(2, limit);
    while (q.step()) {
        out.push_back({q.col_i64(0), q.col_i64(1), q.col_i64(2), q.col_i64(3), q.col_text(4),
                       q.col_i64(5), q.col_text(6), q.col_text(7), q.col_i64(8)});
    }
    return out;
}

std::int64_t CustomerRepository::balance_of(std::int64_t customer_id) {
    Stmt q(db_,
        "SELECT COALESCE(SUM(amount_cents), 0) FROM customer_ledger WHERE customer_id = ?1");
    q.bind(1, customer_id);
    return q.step() ? q.col_i64(0) : 0;
}

} // namespace pos::db
