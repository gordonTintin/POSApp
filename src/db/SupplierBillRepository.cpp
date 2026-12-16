#include "SupplierBillRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "PaymentRepository.h"   // kPaymentMethods
#include "ReversalRepository.h"
#include "SettingsRepository.h"
#include "ShopSettings.h"
#include "Stmt.h"
#include "Transaction.h"
#include "core/BusinessDay.h"
#include "core/Timestamps.h"

#include <nlohmann/json.hpp>

#include <algorithm>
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

constexpr const char* kBillCols =
    "b.id, b.supplier_id, COALESCE(s.name,''), b.reference, b.bill_date, "
    "COALESCE(b.due_date,''), b.total_amount_cents, b.balance_due_cents, b.status, "
    "COALESCE(b.notes,''), b.created_at, "
    "(SELECT COUNT(*) FROM supplier_bill_payments p WHERE p.bill_id = b.id)";

constexpr const char* kBillFrom =
    "FROM supplier_bills b LEFT JOIN suppliers s ON s.id = b.supplier_id ";

SupplierBill read_bill(Stmt& q) {
    SupplierBill b;
    b.id                 = q.col_i64(0);
    b.supplier_id        = q.col_i64(1);
    b.supplier_name      = q.col_text(2);
    b.reference          = q.col_text(3);
    b.bill_date          = q.col_text(4);
    b.due_date           = q.col_text(5);
    b.total_amount_cents = q.col_i64(6);
    b.balance_due_cents  = q.col_i64(7);
    b.status             = q.col_text(8);
    b.notes              = q.col_text(9);
    b.created_at         = q.col_text(10);
    b.payments           = q.col_i64(11);
    return b;
}

void load_payments(DatabaseManager& db, SupplierBill& bill) {
    Stmt q(db,
        "SELECT p.id, p.bill_id, p.amount_cents, p.method, COALESCE(p.external_ref,''), "
        "       p.paid_at, COALESCE(p.recorded_by,0), COALESCE(u.username,''), "
        "       (SELECT COALESCE(SUM(r.amount_cents),0) FROM reversals r "
        "         WHERE r.entity_type='SUPPLIER_BILL_PAYMENT' AND r.entity_id=p.id) "
        "FROM supplier_bill_payments p LEFT JOIN users u ON u.id = p.recorded_by "
        "WHERE p.bill_id = ?1 ORDER BY p.id");
    q.bind(1, bill.id);
    while (q.step()) {
        SupplierBillPayment p;
        p.id           = q.col_i64(0);
        p.bill_id      = q.col_i64(1);
        p.amount_cents = q.col_i64(2);
        p.method       = q.col_text(3);
        p.external_ref = q.col_text(4);
        p.paid_at      = q.col_text(5);
        p.recorded_by  = q.col_i64(6);
        p.username     = q.col_text(7);
        p.reversed_cents = q.col_i64(8);
        bill.payment_rows.push_back(p);
    }
}

std::int64_t supplier_balance(DatabaseManager& db, std::int64_t supplier_id,
                              const std::string& what) {
    Stmt q(db, "SELECT balance_due_cents FROM suppliers WHERE id = ?1");
    q.bind(1, supplier_id);
    if (!q.step())
        throw ValidationError(what + ": unknown supplier id=" + std::to_string(supplier_id));
    return q.col_i64(0);
}

struct BillRow {
    std::int64_t supplier_id;
    std::int64_t total;
    std::int64_t balance;
    std::string  status;
    std::string  reference;
};

BillRow load_bill_row(DatabaseManager& db, std::int64_t bill_id, const std::string& what) {
    Stmt q(db,
        "SELECT supplier_id, total_amount_cents, balance_due_cents, status, reference "
        "FROM supplier_bills WHERE id = ?1");
    q.bind(1, bill_id);
    if (!q.step()) throw ValidationError(what + ": unknown bill id=" + std::to_string(bill_id));
    return {q.col_i64(0), q.col_i64(1), q.col_i64(2), q.col_text(3), q.col_text(4)};
}

} // namespace

std::int64_t SupplierBillRepository::create(std::int64_t actor_id, const SupplierBillInput& in) {
    const Actor manager = require_manager(db_, actor_id, "supplier_bill.create");
    if (in.total_amount_cents <= 0)
        throw ValidationError("supplier_bill_repository: total must be > 0");
    if (!pos::core::is_iso_date(in.bill_date))
        throw ValidationError("supplier_bill_repository: invalid bill_date '" + in.bill_date + "'");
    if (!in.due_date.empty() && !pos::core::is_iso_date(in.due_date))
        throw ValidationError("supplier_bill_repository: invalid due_date '" + in.due_date + "'");

    Transaction tx(db_);
    supplier_balance(db_, in.supplier_id, "supplier_bill.create");

    const std::string ref = trim(in.reference);
    Stmt ins(db_,
        "INSERT INTO supplier_bills (supplier_id, reference, bill_date, due_date, "
        "                            total_amount_cents, balance_due_cents, status, notes, created_by) "
        "VALUES (?1, ?2, ?3, NULLIF(?4,''), ?5, ?5, 'OPEN', NULLIF(?6,''), ?7)");
    ins.bind(1, in.supplier_id);
    ins.bind(2, ref.empty() ? ("BILL-" + std::to_string(manager.id)) : ref);
    ins.bind(3, in.bill_date);
    ins.bind(4, trim(in.due_date));
    ins.bind(5, in.total_amount_cents);
    ins.bind(6, trim(in.notes));
    ins.bind(7, manager.id);
    ins.step();
    const std::int64_t bill_id = sqlite3_last_insert_rowid(db_.raw());

    Stmt bal(db_,
        "UPDATE suppliers SET balance_due_cents = balance_due_cents + ?2 WHERE id = ?1");
    bal.bind(1, in.supplier_id);
    bal.bind(2, in.total_amount_cents);
    bal.step();
    if (sqlite3_changes(db_.raw()) != 1)
        throw std::runtime_error("supplier_bill_repository: supplier balance update failed");

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "SUPPLIER_BILL_CREATED";
    audit.entity_type  = "supplier_bill";
    audit.entity_id    = bill_id;
    audit.details_json = nlohmann::json{
        {"supplier_id", in.supplier_id}, {"total_amount_cents", in.total_amount_cents},
        {"bill_date", in.bill_date}}.dump();

    OutboxEntry out;
    out.entity_type  = "supplier_bill";
    out.entity_id    = bill_id;
    out.operation    = "CREATE";
    out.entity_key   = "supplier_bill:" + std::to_string(bill_id);
    out.payload_json = nlohmann::json{
        {"bill_id", bill_id}, {"supplier_id", in.supplier_id},
        {"total_amount_cents", in.total_amount_cents}, {"status", "OPEN"}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
    return bill_id;
}

void SupplierBillRepository::pay(std::int64_t actor_id, std::int64_t bill_id,
                                 std::int64_t amount_cents, const std::string& method,
                                 const std::string& external_ref) {
    const Actor actor = require_user(db_, actor_id, "supplier_bill.pay");
    if (amount_cents <= 0)
        throw ValidationError("supplier_bill_repository: payment must be > 0");
    bool valid_method = false;
    for (const char* m : kPaymentMethods) if (method == m) valid_method = true;
    if (!valid_method)
        throw ValidationError("supplier_bill_repository: unknown method '" + method + "'");

    Transaction tx(db_);
    const BillRow bill = load_bill_row(db_, bill_id, "supplier_bill.pay");
    if (bill.status == "CANCELLED")
        throw ValidationError("supplier_bill_repository: a cancelled bill cannot be paid");
    if (bill.balance <= 0)
        throw ValidationError("supplier_bill_repository: the bill is already paid");
    if (amount_cents > bill.balance)
        throw ValidationError("supplier_bill_repository: over-payment rejected (" +
                              std::to_string(amount_cents) + " > balance " +
                              std::to_string(bill.balance) + ")");

    Stmt ins(db_,
        "INSERT INTO supplier_bill_payments (bill_id, amount_cents, method, external_ref, "
        "                                   recorded_by) "
        "VALUES (?1, ?2, ?3, NULLIF(?4,''), ?5)");
    ins.bind(1, bill_id);
    ins.bind(2, amount_cents);
    ins.bind(3, method);
    ins.bind(4, trim(external_ref));
    ins.bind(5, actor.id);
    ins.step();
    const std::int64_t payment_id = sqlite3_last_insert_rowid(db_.raw());

    const std::int64_t new_balance = bill.balance - amount_cents;
    Stmt upd(db_,
        "UPDATE supplier_bills SET balance_due_cents = ?2, "
        "       status = CASE WHEN ?2 = 0 THEN 'PAID' ELSE status END WHERE id = ?1");
    upd.bind(1, bill_id);
    upd.bind(2, new_balance);
    upd.step();

    Stmt sup(db_, "UPDATE suppliers SET balance_due_cents = balance_due_cents - ?2 WHERE id = ?1");
    sup.bind(1, bill.supplier_id);
    sup.bind(2, amount_cents);
    sup.step();
    if (sqlite3_changes(db_.raw()) != 1)
        throw std::runtime_error("supplier_bill_repository: supplier balance update failed");

    AuditEntry audit;
    audit.user_id      = actor.id;
    audit.username     = actor.username;
    audit.action_type  = "SUPPLIER_BILL_PAYMENT";
    audit.entity_type  = "supplier_bill_payment";
    audit.entity_id    = payment_id;
    audit.details_json = nlohmann::json{
        {"bill_id", bill_id}, {"reference", bill.reference}, {"amount_cents", amount_cents},
        {"method", method}, {"balance_after", new_balance}}.dump();

    OutboxEntry out;
    out.entity_type  = "supplier_bill_payment";
    out.entity_id    = payment_id;
    out.operation    = "CREATE";
    out.entity_key   = "supplier_bill_payment:" + std::to_string(payment_id);
    out.payload_json = nlohmann::json{
        {"payment_id", payment_id}, {"bill_id", bill_id},
        {"amount_cents", amount_cents}, {"method", method}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
}

std::int64_t SupplierBillRepository::reverse_payment(std::int64_t actor_id,
                                                     std::int64_t payment_id,
                                                     std::int64_t amount_cents,
                                                     const std::string& reason) {
    const Actor manager = require_manager(db_, actor_id, "supplier_bill.reverse_payment");
    const std::string clean_reason = trim(reason);
    if (clean_reason.empty())
        throw ValidationError("supplier_bill_repository: a reversal reason is required");
    if (amount_cents <= 0)
        throw ValidationError("supplier_bill_repository: reversal must be > 0");

    Transaction tx(db_);

    std::int64_t bill_id = 0;
    std::int64_t paid = 0;
    {
        Stmt q(db_,
            "SELECT bill_id, amount_cents FROM supplier_bill_payments WHERE id = ?1");
        q.bind(1, payment_id);
        if (!q.step())
            throw ValidationError("supplier_bill_repository: unknown payment id=" +
                                  std::to_string(payment_id));
        bill_id = q.col_i64(0);
        paid    = q.col_i64(1);
        const std::int64_t already = ReversalRepository(db_).reversed_total(
            reversal::kSupplierBillPayment, payment_id);
        if (already + amount_cents > paid)
            throw ValidationError("supplier_bill_repository: over-reverse rejected (" +
                                  std::to_string(already) + " reversed of " +
                                  std::to_string(paid) + ")");
    }
    const BillRow bill = load_bill_row(db_, bill_id, "supplier_bill.reverse_payment");

    // 1) shared reversals row (never deletes anything)
    const std::int64_t reversal_id = ReversalRepository(db_).reverse(
        actor_id, reversal::kSupplierBillPayment, payment_id, amount_cents, clean_reason);

    // 2) compensating accounting: the shop owes the supplier again and the bill's
    //    balance rises by the reversed amount, but never past what was owed.
    const std::int64_t new_balance =
        std::min(bill.total, bill.balance + amount_cents);

    Stmt upd(db_,
        "UPDATE supplier_bills SET balance_due_cents = ?2, "
        "       status = CASE WHEN ?2 > 0 THEN 'OPEN' ELSE status END WHERE id = ?1");
    upd.bind(1, bill_id);
    upd.bind(2, new_balance);
    upd.step();

    Stmt sup(db_, "UPDATE suppliers SET balance_due_cents = balance_due_cents + ?2 WHERE id = ?1");
    sup.bind(1, bill.supplier_id);
    sup.bind(2, amount_cents);
    sup.step();

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "SUPPLIER_BILL_PAYMENT_REVERSED";
    audit.entity_type  = "supplier_bill_payment";
    audit.entity_id    = payment_id;
    audit.details_json = nlohmann::json{
        {"reversal_id", reversal_id}, {"bill_id", bill_id},
        {"amount_cents", amount_cents}, {"reason", clean_reason}}.dump();

    OutboxEntry out;
    out.entity_type  = "supplier_bill_payment";
    out.entity_id    = payment_id;
    // The payment row is not deleted; the reversal is an UPDATE of its effect,
    // and the shared `reversals` row (written by ReversalRepository::reverse)
    // carries the amount and reason for the cloud side.
    out.operation    = "UPDATE";
    out.entity_key   = "supplier_bill_payment:" + std::to_string(payment_id);
    out.payload_json = nlohmann::json{
        {"payment_id", payment_id}, {"bill_id", bill_id},
        {"amount_cents", amount_cents}, {"reason", clean_reason}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
    return reversal_id;
}

std::vector<SupplierBill> SupplierBillRepository::list(bool include_cancelled, int limit) {
    std::vector<SupplierBill> out;
    if (limit <= 0) limit = 200;
    std::string sql = std::string("SELECT ") + kBillCols + kBillFrom;
    if (!include_cancelled) sql += "WHERE b.status <> 'CANCELLED' ";
    sql += "ORDER BY b.id DESC LIMIT ?1";
    Stmt q(db_, sql);
    q.bind(1, limit);
    while (q.step()) out.push_back(read_bill(q));
    return out;
}

std::optional<SupplierBill> SupplierBillRepository::find_by_id(std::int64_t bill_id) {
    SupplierBill bill;
    {
        Stmt q(db_, std::string("SELECT ") + kBillCols + kBillFrom + "WHERE b.id = ?1");
        q.bind(1, bill_id);
        if (!q.step()) return std::nullopt;
        bill = read_bill(q);
    }
    load_payments(db_, bill);
    return bill;
}

// Stage 19c-3: a supplier's payment history. Read-only; the reversal reasons
// come from the shared reversals table, so nothing new is stored.
std::vector<SupplierBillRepository::SupplierPaymentHistoryRow>
SupplierBillRepository::payment_history(std::int64_t supplier_id, const std::string& from,
                                        const std::string& to) {
    std::vector<SupplierPaymentHistoryRow> out;
    std::string sql =
        "SELECT p.id, p.bill_id, p.amount_cents, p.method, COALESCE(p.external_ref,''), "
        "       p.paid_at, COALESCE(p.recorded_by,0), COALESCE(u.username,''), "
        "       COALESCE((SELECT SUM(r.amount_cents) FROM reversals r "
        "                 WHERE r.entity_type = 'SUPPLIER_BILL_PAYMENT' "
        "                   AND r.entity_id = p.id), 0), "
        "       b.reference "
        "FROM supplier_bill_payments p "
        "JOIN supplier_bills b ON b.id = p.bill_id "
        "LEFT JOIN users u ON u.id = p.recorded_by "
        "WHERE b.supplier_id = ?1";
    const bool ranged = !from.empty() && !to.empty();
    // Stage 20: the range is the business-timezone window, through the one boundary.
    pos::core::UtcWindow window;
    if (ranged) {
        SettingsRepository settings(db_);
        window = pos::core::utc_window_for_range(
            from, to, pos::settings::ShopSettings(settings).business_timezone());
        sql += " AND p.paid_at >= ?2 AND p.paid_at < ?3";
    }
    sql += " ORDER BY p.paid_at, p.id";
    Stmt q(db_, sql);
    q.bind(1, supplier_id);
    if (ranged) { q.bind(2, window.start_iso); q.bind(3, window.end_iso); }
    while (q.step()) {
        SupplierPaymentHistoryRow row;
        row.payment.id             = q.col_i64(0);
        row.payment.bill_id        = q.col_i64(1);
        row.payment.amount_cents   = q.col_i64(2);
        row.payment.method         = q.col_text(3);
        row.payment.external_ref   = q.col_text(4);
        row.payment.paid_at        = q.col_text(5);
        row.payment.recorded_by    = q.col_i64(6);
        row.payment.username       = q.col_text(7);
        row.payment.reversed_cents = q.col_i64(8);
        row.bill_id                = q.col_i64(1);
        row.bill_reference         = q.col_text(9);
        out.push_back(std::move(row));
    }
    // Attach each payment's reversal rows (reason, who, when).
    ReversalRepository rev(db_);
    for (auto& row : out)
        row.reversals = rev.list_for(reversal::kSupplierBillPayment, row.payment.id);
    return out;
}

} // namespace pos::db
