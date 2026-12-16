#include "ExpenseRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "PaymentRepository.h"   // kPaymentMethods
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

constexpr const char* kExpenseCols =
    "e.id, e.category, e.title, e.amount_cents, e.method, COALESCE(e.payee,''), "
    "COALESCE(e.notes,''), e.expense_date, COALESCE(e.created_by,0), "
    "COALESCE(u.username,''), e.created_at";

constexpr const char* kExpenseFrom =
    " FROM expenses e LEFT JOIN users u ON u.id = e.created_by ";

Expense read_expense(Stmt& q) {
    Expense e;
    e.id                   = q.col_i64(0);
    e.category             = q.col_text(1);
    e.title                = q.col_text(2);
    e.amount_cents         = q.col_i64(3);
    e.method               = q.col_text(4);
    e.payee                = q.col_text(5);
    e.notes                = q.col_text(6);
    e.expense_date         = q.col_text(7);
    e.created_by           = q.col_i64(8);
    e.created_by_username  = q.col_text(9);
    e.created_at           = q.col_text(10);
    return e;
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

bool valid_method(const std::string& method) {
    for (const char* m : kPaymentMethods)
        if (method == m) return true;
    return false;
}

} // namespace

std::int64_t ExpenseRepository::record(std::int64_t actor_id, const ExpenseInput& in) {
    const Actor manager = require_manager(db_, actor_id, "expense.record");

    const std::string category = trim(in.category);
    const std::string title    = trim(in.title);
    // Stage 20: the default expense date is the business day (configured zone),
    // not the UTC day.
    std::string date = in.expense_date;
    if (date.empty()) {
        SettingsRepository settings(db_);
        date = pos::core::today_business_date(
            pos::settings::ShopSettings(settings).business_timezone());
    }
    if (category.empty())
        throw ValidationError("expense_repository: category must not be empty");
    if (title.empty())
        throw ValidationError("expense_repository: title must not be empty");
    if (in.amount_cents <= 0)
        throw ValidationError("expense_repository: amount_cents must be > 0");
    if (!valid_method(in.method))
        throw ValidationError("expense_repository: unknown method '" + in.method + "'");
    if (!pos::core::is_iso_date(date))
        throw ValidationError("expense_repository: invalid expense_date '" + date +
                              "' (expected YYYY-MM-DD)");

    Transaction tx(db_);

    Stmt ins(db_,
        "INSERT INTO expenses (category, title, amount_cents, method, payee, notes, "
        "                      expense_date, created_by) "
        "VALUES (?1, ?2, ?3, ?4, NULLIF(?5,''), NULLIF(?6,''), ?7, ?8)");
    ins.bind(1, category);
    ins.bind(2, title);
    ins.bind(3, in.amount_cents);
    ins.bind(4, in.method);
    ins.bind(5, trim(in.payee));
    ins.bind(6, trim(in.notes));
    ins.bind(7, date);
    ins.bind(8, manager.id);
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "EXPENSE_RECORDED";
    audit.entity_type = "expense";
    audit.entity_id   = id;
    audit.details_json = nlohmann::json{
        {"category", category}, {"title", title},
        {"amount_cents", in.amount_cents}, {"method", in.method},
        {"expense_date", date}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "expense";
    sync_row.entity_id    = id;
    sync_row.operation    = "CREATE";
    sync_row.payload_json = nlohmann::json{
        {"id", id}, {"category", category}, {"title", title},
        {"amount_cents", in.amount_cents}, {"method", in.method},
        {"expense_date", date}, {"created_by", manager.id}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

// ---------------------------------------------------------------------------
// 19b-2 (schema v18) — expense reversals
//
// The expense row is immutable: a correction is a reversal row plus a new
// expense. The cap reads the current reversed total inside the transaction, so a
// stale UI value can never over-reverse.
// ---------------------------------------------------------------------------
std::int64_t ExpenseRepository::reverse_expense(std::int64_t expense_id,
                                                std::int64_t amount_cents,
                                                const std::string& reason,
                                                std::int64_t user_id) {
    // Validate before taking the write lock (Stage 15 pattern).
    const Actor manager = require_manager(db_, user_id, "expense.reverse");
    const std::string clean_reason = trim(reason);
    if (clean_reason.empty())
        throw ValidationError("expense: a reason is required to reverse an expense");
    if (amount_cents <= 0)
        throw ValidationError("expense: reversal amount must be > 0");
    if (expense_id <= 0)
        throw ValidationError("expense: expense_id must be positive");

    Transaction tx(db_);

    // Original amount, read inside the transaction.
    std::int64_t original = 0;
    {
        Stmt q(db_, "SELECT amount_cents FROM expenses WHERE id = ?1");
        q.bind(1, expense_id);
        if (!q.step())
            throw ValidationError("expense: no expense with id " +
                                  std::to_string(expense_id));
        original = q.col_i64(0);
    }
    // Already reversed, read inside the transaction -- never from the UI.
    const std::int64_t reversed = reversed_cents(expense_id);

    if (reversed + amount_cents > original)
        throw ValidationError(
            "expense: over-reverse rejected (" + std::to_string(reversed) +
            " already reversed of " + std::to_string(original) + ", tried " +
            std::to_string(amount_cents) + ")");

    Stmt ins(db_,
        "INSERT INTO expense_reversals (expense_id, amount_cents, reason, reversed_by_id) "
        "VALUES (?1, ?2, ?3, ?4)");
    ins.bind(1, expense_id);
    ins.bind(2, amount_cents);
    ins.bind(3, clean_reason);
    ins.bind(4, manager.id);
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "EXPENSE_REVERSED";
    audit.entity_type  = "expense";
    audit.entity_id    = expense_id;
    audit.details_json = nlohmann::json{
        {"reversal_id", id}, {"amount_cents", amount_cents},
        {"reason", clean_reason}, {"original_cents", original},
        {"reversed_before", reversed}}.dump();

    // UPDATE on the original expense (as 17c: the original row is immutable; the
    // reversal row carries the amount and reason).
    OutboxEntry sync_row;
    sync_row.entity_type  = "expense";
    sync_row.entity_id    = expense_id;
    sync_row.operation    = "UPDATE";
    sync_row.payload_json = nlohmann::json{
        {"id", expense_id}, {"reversal_id", id}, {"reversed_cents", reversed + amount_cents},
        {"amount_cents", amount_cents}, {"reason", clean_reason},
        {"reversed_by", manager.id}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

std::vector<ExpenseReversal> ExpenseRepository::reversals_for(std::int64_t expense_id) {
    std::vector<ExpenseReversal> out;
    Stmt q(db_,
        "SELECT r.id, r.expense_id, r.amount_cents, r.reason, r.reversed_by_id, "
        "       COALESCE(u.username,''), r.created_at "
        "FROM expense_reversals r LEFT JOIN users u ON u.id = r.reversed_by_id "
        "WHERE r.expense_id = ?1 ORDER BY r.id");
    q.bind(1, expense_id);
    while (q.step()) {
        ExpenseReversal r;
        r.id                   = q.col_i64(0);
        r.expense_id           = q.col_i64(1);
        r.amount_cents         = q.col_i64(2);
        r.reason               = q.col_text(3);
        r.reversed_by_id       = q.col_i64(4);
        r.reversed_by_username = q.col_text(5);
        r.created_at           = q.col_text(6);
        out.push_back(r);
    }
    return out;
}

std::int64_t ExpenseRepository::reversed_cents(std::int64_t expense_id) {
    Stmt q(db_, "SELECT COALESCE(SUM(amount_cents),0) FROM expense_reversals "
                "WHERE expense_id = ?1");
    q.bind(1, expense_id);
    return q.step() ? q.col_i64(0) : 0;
}

std::vector<Expense> ExpenseRepository::list(const std::string& from_date,
                                             const std::string& to_date, int limit) {
    std::vector<Expense> out;
    if (limit <= 0) limit = 500;
    Stmt q(db_, std::string("SELECT ") + kExpenseCols + kExpenseFrom +
                   "WHERE e.expense_date >= ?1 AND e.expense_date <= ?2 "
                   "ORDER BY e.expense_date DESC, e.id DESC LIMIT ?3");
    q.bind(1, from_date);
    q.bind(2, to_date);
    q.bind(3, limit);
    while (q.step()) out.push_back(read_expense(q));
    return out;
}

std::vector<ExpenseTotal> ExpenseRepository::totals_by_category(const std::string& from_date,
                                                                const std::string& to_date) {
    std::vector<ExpenseTotal> out;
    // 19b-2: each category total is gross minus the reversals of its expenses.
    // A category whose expenses are fully reversed still lists with 0, so the
    // row does not silently disappear.
    Stmt q(db_,
        "SELECT e.category, COUNT(*), "
        "       COALESCE(SUM(e.amount_cents),0) - "
        "       COALESCE((SELECT SUM(r.amount_cents) FROM expense_reversals r "
        "                 JOIN expenses re ON re.id = r.expense_id "
        "                 WHERE re.category = e.category "
        "                   AND re.expense_date >= ?1 AND re.expense_date <= ?2), 0) "
        "FROM expenses e WHERE e.expense_date >= ?1 AND e.expense_date <= ?2 "
        "GROUP BY e.category ORDER BY SUM(e.amount_cents) DESC");
    q.bind(1, from_date);
    q.bind(2, to_date);
    while (q.step()) out.push_back({q.col_text(0), q.col_i64(1), q.col_i64(2)});
    return out;
}

std::int64_t ExpenseRepository::total_cents(const std::string& from_date,
                                            const std::string& to_date) {
    // 19b-2: net reversals here, at the single source every consumer uses
    // (Expenses page, Reports). A reversed expense does not count towards totals.
    Stmt q(db_,
        "SELECT COALESCE(SUM(e.amount_cents),0) - "
        "       COALESCE((SELECT SUM(r.amount_cents) FROM expense_reversals r "
        "                 JOIN expenses re ON re.id = r.expense_id "
        "                 WHERE re.expense_date >= ?1 AND re.expense_date <= ?2), 0) "
        "FROM expenses e WHERE e.expense_date >= ?1 AND e.expense_date <= ?2");
    q.bind(1, from_date);
    q.bind(2, to_date);
    return q.step() ? q.col_i64(0) : 0;
}

} // namespace pos::db
