#include "ReversalRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "SettingsRepository.h"
#include "ShopSettings.h"
#include "Stmt.h"
#include "Transaction.h"
#include "core/BusinessDay.h"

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

// Original amount of the reversed row, for the over-reverse cap. Each entity
// type reads its own table; the shared reversals table only stores the id.
std::int64_t original_amount(DatabaseManager& db, const std::string& entity_type,
                             std::int64_t entity_id) {
    const char* sql = nullptr;
    if (entity_type == reversal::kPayment)
        sql = "SELECT amount_cents FROM payments WHERE id = ?1";
    else if (entity_type == reversal::kCustomerPayment)
        // PAYMENT ledger rows are negative (they reduce the balance); the
        // reversible amount is its magnitude.
        sql = "SELECT -amount_cents FROM customer_ledger WHERE id = ?1 AND kind = 'PAYMENT'";
    else if (entity_type == reversal::kSupplierBillPayment)
        sql = "SELECT amount_cents FROM supplier_bill_payments WHERE id = ?1";
    else
        throw ValidationError("reversal: unknown entity_type '" + entity_type + "'");

    Stmt q(db, sql);
    q.bind(1, entity_id);
    if (!q.step())
        throw ValidationError("reversal: no " + entity_type + " row with id=" +
                              std::to_string(entity_id));
    return q.col_i64(0);
}

std::int64_t already_reversed(DatabaseManager& db, const std::string& entity_type,
                              std::int64_t entity_id) {
    Stmt q(db,
        "SELECT COALESCE(SUM(amount_cents), 0) FROM reversals "
        "WHERE entity_type = ?1 AND entity_id = ?2");
    q.bind(1, entity_type);
    q.bind(2, entity_id);
    return q.step() ? q.col_i64(0) : 0;
}

Reversal read_reversal(Stmt& q) {
    Reversal r;
    r.id                 = q.col_i64(0);
    r.entity_type        = q.col_text(1);
    r.entity_id          = q.col_i64(2);
    r.amount_cents       = q.col_i64(3);
    r.reason             = q.col_text(4);
    r.reversed_by_id     = q.col_i64(5);
    r.reversed_by_username = q.col_text(6);
    r.created_at         = q.col_text(7);
    return r;
}

constexpr const char* kReversalSelect =
    "SELECT r.id, r.entity_type, r.entity_id, r.amount_cents, r.reason, "
    "       r.reversed_by_id, COALESCE(u.username,''), r.created_at "
    "FROM reversals r LEFT JOIN users u ON u.id = r.reversed_by_id ";

} // namespace

std::int64_t ReversalRepository::reverse(std::int64_t actor_id,
                                         const std::string& entity_type,
                                         std::int64_t entity_id,
                                         std::int64_t amount_cents,
                                         const std::string& reason) {
    // Validate before taking the write lock.
    const Actor manager = require_manager(db_, actor_id, "reversal.reverse");
    const std::string clean_reason = trim(reason);
    if (clean_reason.empty())
        throw ValidationError("reversal: a reason is required");
    if (amount_cents <= 0)
        throw ValidationError("reversal: amount_cents must be > 0");
    if (entity_id <= 0)
        throw ValidationError("reversal: entity_id must be positive");

    Transaction tx(db_);

    const std::int64_t original = original_amount(db_, entity_type, entity_id);
    const std::int64_t reversed = already_reversed(db_, entity_type, entity_id);
    if (reversed + amount_cents > original)
        throw ValidationError(
            "reversal: over-reverse rejected (" + std::to_string(reversed) + " already " +
            "reversed of " + std::to_string(original) + ", tried " +
            std::to_string(amount_cents) + ")");

    Stmt ins(db_,
        "INSERT INTO reversals (entity_type, entity_id, amount_cents, reason, reversed_by_id) "
        "VALUES (?1, ?2, ?3, ?4, ?5)");
    ins.bind(1, entity_type);
    ins.bind(2, entity_id);
    ins.bind(3, amount_cents);
    ins.bind(4, clean_reason);
    ins.bind(5, manager.id);
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "PAYMENT_REVERSED";
    audit.entity_type  = entity_type;
    audit.entity_id    = entity_id;
    audit.details_json = nlohmann::json{
        {"reversal_id", id}, {"amount_cents", amount_cents},
        {"reason", clean_reason}, {"original_cents", original},
        {"reversed_before", reversed}}.dump();

    OutboxEntry out;
    out.entity_type  = "reversal";
    out.entity_id    = id;
    out.operation    = "CREATE";
    out.entity_key   = "reversal:" + entity_type + ":" + std::to_string(entity_id) + ":" +
                       std::to_string(id);
    out.payload_json = nlohmann::json{
        {"reversal_id", id}, {"entity_type", entity_type}, {"entity_id", entity_id},
        {"amount_cents", amount_cents}, {"reason", clean_reason},
        {"reversed_by", manager.id}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
    return id;
}

std::vector<Reversal> ReversalRepository::list_for(const std::string& entity_type,
                                                  std::int64_t entity_id) const {
    std::vector<Reversal> out;
    Stmt q(db_, std::string(kReversalSelect) +
                   "WHERE r.entity_type = ?1 AND r.entity_id = ?2 ORDER BY r.id");
    q.bind(1, entity_type);
    q.bind(2, entity_id);
    while (q.step()) out.push_back(read_reversal(q));
    return out;
}

std::int64_t ReversalRepository::reversed_total(const std::string& entity_type,
                                                std::int64_t entity_id) const {
    return already_reversed(db_, entity_type, entity_id);
}

std::vector<Reversal> ReversalRepository::list_by_date(const std::string& date_yyyy_mm_dd) const {
    std::vector<Reversal> out;
    // Stage 20: the business-timezone window of the day, through the one boundary.
    const auto w = pos::core::utc_window_for(date_yyyy_mm_dd, business_zone());
    Stmt q(db_, std::string(kReversalSelect) +
                   "WHERE r.created_at >= ?1 AND r.created_at < ?2 "
                   "ORDER BY r.id DESC");
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    while (q.step()) out.push_back(read_reversal(q));
    return out;
}

std::int64_t ReversalRepository::reversed_customer_cash_by_payment_date(
    const std::string& date_yyyy_mm_dd) const {
    // The cash row's money date is payments.paid_at, the same day key
    // day_receipts uses; reversals are counted on the payment's day so a
    // same-day charge/pay/reverse nets to zero. Stage 19c: delegates to the
    // range implementation with from == to.
    return reversed_customer_cash_by_payment_date_in_range(date_yyyy_mm_dd, date_yyyy_mm_dd);
}

std::int64_t ReversalRepository::reversed_total_by_date(const std::string& entity_type,
                                                        const std::string& date_yyyy_mm_dd) const {
    // Stage 19c: one implementation. A day is a range whose ends are the same
    // date, so the range report and the single-day functions cannot disagree.
    return reversed_total_in_range(entity_type, date_yyyy_mm_dd, date_yyyy_mm_dd);
}

std::int64_t ReversalRepository::reversed_total_in_range(
    const std::string& entity_type, const std::string& from_yyyy_mm_dd,
    const std::string& to_yyyy_mm_dd) const {
    // Stage 20: the bounds are the business-timezone UTC window of [from, to],
    // resolved by the caller (ReportsRepository) through the one boundary.
    Stmt q(db_,
        "SELECT COALESCE(SUM(amount_cents), 0) FROM reversals "
        "WHERE entity_type = ?1 AND created_at >= ?2 AND created_at < ?3");
    const auto w = pos::core::utc_window_for_range(from_yyyy_mm_dd, to_yyyy_mm_dd,
                                                   business_zone());
    q.bind(1, entity_type);
    q.bind(2, w.start_iso);
    q.bind(3, w.end_iso);
    return q.step() ? q.col_i64(0) : 0;
}

std::int64_t ReversalRepository::reversed_customer_cash_by_payment_date_in_range(
    const std::string& from_yyyy_mm_dd, const std::string& to_yyyy_mm_dd) const {
    Stmt q(db_,
        "SELECT COALESCE(SUM(r.amount_cents), 0) "
        "FROM reversals r JOIN payments p ON p.customer_payment_id = r.entity_id "
        "WHERE r.entity_type = 'CUSTOMER_PAYMENT' AND p.paid_at >= ?1 AND p.paid_at < ?2");
    const auto w = pos::core::utc_window_for_range(from_yyyy_mm_dd, to_yyyy_mm_dd,
                                                   business_zone());
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    return q.step() ? q.col_i64(0) : 0;
}

// The business timezone, through the one ShopSettings accessor.
std::string ReversalRepository::business_zone() const {
    pos::db::SettingsRepository settings(db_);
    pos::settings::ShopSettings shop(settings);
    return shop.business_timezone();
}

} // namespace pos::db
