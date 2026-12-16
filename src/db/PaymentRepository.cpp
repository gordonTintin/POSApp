#include "PaymentRepository.h"

#include "Authz.h"
#include "Outbox.h"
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

constexpr const char* kPaymentCols =
    "p.id, p.direction, p.reference_type, COALESCE(p.reference_id,0), p.amount_cents, "
    "p.method, COALESCE(p.external_ref,''), p.paid_at, COALESCE(p.recorded_by,0), "
    "COALESCE(u.username,''), p.created_at";

constexpr const char* kPaymentFrom =
    " FROM payments p LEFT JOIN users u ON u.id = p.recorded_by ";

Payment read_payment(Stmt& q) {
    Payment p;
    p.id                   = q.col_i64(0);
    p.direction            = q.col_text(1);
    p.reference_type       = q.col_text(2);
    p.reference_id         = q.col_i64(3);
    p.amount_cents         = q.col_i64(4);
    p.method               = q.col_text(5);
    p.external_ref         = q.col_text(6);
    p.paid_at              = q.col_text(7);
    p.recorded_by          = q.col_i64(8);
    p.recorded_by_username = q.col_text(9);
    p.created_at           = q.col_text(10);
    return p;
}

struct ValidationError : std::invalid_argument {
    explicit ValidationError(const std::string& what) : std::invalid_argument(what) {}
};

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

bool one_of(const std::string& v, const char* const* list, int n) {
    return std::find_if(list, list + n, [&](const char* x) { return v == x; }) != list + n;
}

} // namespace

std::int64_t PaymentRepository::record(std::int64_t actor_id, const PaymentInput& in) {
    const Actor actor = require_user(db_, actor_id, "payment.record");
    if (in.direction != "INBOUND_CUSTOMER" && in.direction != "OUTBOUND_SUPPLIER")
        throw ValidationError("payment_repository: unknown direction '" + in.direction + "'");
    if (!one_of(in.method, kPaymentMethods, 4))
        throw ValidationError("payment_repository: unknown method '" + in.method + "'");
    if (in.reference_type != "SALE" && in.reference_type != "SUPPLIER_BILL" &&
        in.reference_type != "DUE_REMINDER")
        throw ValidationError("payment_repository: unknown reference_type '" + in.reference_type +
                              "'");
    if (in.amount_cents <= 0)
        throw ValidationError("payment_repository: amount_cents must be > 0");
    if (in.reference_id < 0)
        throw ValidationError("payment_repository: reference_id must not be negative");

    // Direction must agree with the reference kind.
    if (in.reference_type == "SUPPLIER_BILL" && in.direction != "OUTBOUND_SUPPLIER")
        throw ValidationError("payment_repository: SUPPLIER_BILL must be OUTBOUND_SUPPLIER");
    if (in.reference_type == "SALE" && in.direction != "INBOUND_CUSTOMER")
        throw ValidationError("payment_repository: SALE must be INBOUND_CUSTOMER");

    const std::string paid_at = in.paid_at.empty() ? pos::core::iso_now() : in.paid_at;

    // Privileged financial outflow: manager only. Owner pays for themself.
    if (in.direction == "OUTBOUND_SUPPLIER" && !actor.is_manager())
        throw PermissionDenied("payment.record: OUTBOUND_SUPPLIER requires Manager role");

    Transaction tx(db_);

    std::int64_t supplier_id = 0;
    std::int64_t due_id      = 0;
    std::int64_t due_balance_after = 0;
    std::string label;

    if (in.reference_type == "SALE" && in.reference_id > 0) {
        Stmt q(db_, "SELECT receipt_no FROM sales WHERE id = ?1");
        q.bind(1, in.reference_id);
        if (!q.step())
            throw ValidationError("payment_repository: unknown sale id=" +
                                  std::to_string(in.reference_id));
        label = q.col_text(0);
    } else if (in.reference_type == "SUPPLIER_BILL" && in.reference_id > 0) {
        Stmt q(db_, "SELECT name, balance_due_cents FROM suppliers WHERE id = ?1");
        q.bind(1, in.reference_id);
        if (!q.step())
            throw ValidationError("payment_repository: unknown supplier id=" +
                                  std::to_string(in.reference_id));
        supplier_id = in.reference_id;
        label = q.col_text(0);
        if (in.amount_cents > q.col_i64(1))
            throw ValidationError("payment_repository: payment exceeds the supplier balance (" +
                                  std::to_string(q.col_i64(1)) + " cents)");
    } else if (in.reference_type == "DUE_REMINDER" && in.reference_id > 0) {
        Stmt q(db_, "SELECT party_name, balance_due_cents, status FROM due_reminders WHERE id = ?1");
        q.bind(1, in.reference_id);
        if (!q.step())
            throw ValidationError("payment_repository: unknown due reminder id=" +
                                  std::to_string(in.reference_id));
        due_id = in.reference_id;
        label = q.col_text(0);
        if (q.col_text(2) == "PAID")
            throw ValidationError("payment_repository: due reminder is already paid");
        const std::int64_t balance = q.col_i64(1);
        if (in.amount_cents > balance)
            throw ValidationError("payment_repository: payment exceeds the reminder balance (" +
                                  std::to_string(balance) + " cents)");
        due_balance_after = balance - in.amount_cents;
    }

    Stmt ins(db_,
        "INSERT INTO payments (direction, reference_type, reference_id, amount_cents, method, "
        "                      external_ref, paid_at, recorded_by) "
        "VALUES (?1, ?2, NULLIF(?3,0), ?4, ?5, NULLIF(?6,''), ?7, ?8)");
    ins.bind(1, in.direction);
    ins.bind(2, in.reference_type);
    ins.bind(3, in.reference_id);
    ins.bind(4, in.amount_cents);
    ins.bind(5, in.method);
    ins.bind(6, trim(in.external_ref));
    ins.bind(7, paid_at);
    ins.bind(8, actor.id);
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    if (supplier_id > 0) {
        Stmt upd(db_,
            "UPDATE suppliers SET balance_due_cents = balance_due_cents - ?2 WHERE id = ?1");
        upd.bind(1, supplier_id);
        upd.bind(2, in.amount_cents);
        upd.step();
    }
    if (due_id > 0) {
        Stmt upd(db_,
            "UPDATE due_reminders SET balance_due_cents = ?2, "
            "       status = CASE WHEN ?2 = 0 THEN 'PAID' ELSE status END "
            "WHERE id = ?1");
        upd.bind(1, due_id);
        upd.bind(2, due_balance_after);
        upd.step();
    }

    AuditEntry audit;
    audit.user_id     = actor.id;
    audit.username    = actor.username;
    audit.action_type = "PAYMENT_RECORDED";
    audit.entity_type = "payment";
    audit.entity_id   = id;
    audit.details_json = nlohmann::json{
        {"direction", in.direction}, {"reference_type", in.reference_type},
        {"reference_id", in.reference_id}, {"reference", label},
        {"amount_cents", in.amount_cents}, {"method", in.method}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "payment";
    sync_row.entity_id    = id;
    sync_row.operation    = "CREATE";
    sync_row.payload_json = nlohmann::json{
        {"id", id}, {"direction", in.direction},
        {"reference_type", in.reference_type}, {"reference_id", in.reference_id},
        {"amount_cents", in.amount_cents}, {"method", in.method},
        {"paid_at", paid_at}, {"recorded_by", actor.id}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

std::vector<Payment> PaymentRepository::list(const std::string& date_yyyy_mm_dd, int limit) {
    // Stage 20: a day is a one-day range in the business timezone, so this and
    // list_range() share the same local-midnight window.
    return list_range(date_yyyy_mm_dd, date_yyyy_mm_dd, {}, limit);
}

std::vector<Payment> PaymentRepository::list_range(const std::string& from_yyyy_mm_dd,
                                                   const std::string& to_yyyy_mm_dd,
                                                   const std::string& method, int limit) {
    std::vector<Payment> out;
    if (limit <= 0) limit = 500;
    // Stage 20: the bounds are the business-timezone window of [from, to] (a
    // single day is from == to), through the one boundary, plus an optional method.
    SettingsRepository settings(db_);
    const auto w = pos::core::utc_window_for_range(
        from_yyyy_mm_dd, to_yyyy_mm_dd, pos::settings::ShopSettings(settings).business_timezone());
    std::string sql = std::string("SELECT ") + kPaymentCols + kPaymentFrom +
                      "WHERE p.paid_at >= ?1 AND p.paid_at < ?2 ";
    if (!method.empty()) sql += "AND p.method = ?4 ";
    sql += "ORDER BY p.id DESC LIMIT ?3";
    Stmt q(db_, sql);
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    q.bind(3, limit);
    if (!method.empty()) q.bind(4, method);
    while (q.step()) out.push_back(read_payment(q));
    return out;
}

std::optional<Payment> PaymentRepository::find_by_id(std::int64_t id) {
    Stmt q(db_, std::string("SELECT ") + kPaymentCols + kPaymentFrom + "WHERE p.id = ?1");
    q.bind(1, id);
    if (!q.step()) return std::nullopt;
    return read_payment(q);
}

} // namespace pos::db
