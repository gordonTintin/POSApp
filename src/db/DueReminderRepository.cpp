#include "DueReminderRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"
#include "core/Timestamps.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

constexpr const char* kReminderCols =
    "r.id, r.party_type, r.party_name, COALESCE(r.supplier_id,0), "
    "COALESCE(r.reference_code,''), r.total_amount_cents, r.balance_due_cents, "
    "r.due_date, r.status, COALESCE(r.notes,''), r.created_at";

DueReminder read_reminder(Stmt& q) {
    DueReminder r;
    r.id                 = q.col_i64(0);
    r.party_type         = q.col_text(1);
    r.party_name         = q.col_text(2);
    r.supplier_id        = q.col_i64(3);
    r.reference_code     = q.col_text(4);
    r.total_amount_cents = q.col_i64(5);
    r.balance_due_cents  = q.col_i64(6);
    r.due_date           = q.col_text(7);
    r.status             = q.col_text(8);
    r.notes              = q.col_text(9);
    r.created_at         = q.col_text(10);
    return r;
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

nlohmann::json to_json(const DueReminder& r) {
    return nlohmann::json{
        {"id", r.id}, {"party_type", r.party_type}, {"party_name", r.party_name},
        {"supplier_id", r.supplier_id}, {"reference_code", r.reference_code},
        {"total_amount_cents", r.total_amount_cents},
        {"balance_due_cents", r.balance_due_cents},
        {"due_date", r.due_date}, {"status", r.status}};
}

DueReminder load_or_throw(DatabaseManager& db, std::int64_t id, const std::string& what) {
    Stmt q(db, std::string("SELECT ") + kReminderCols + " FROM due_reminders r WHERE r.id = ?1");
    q.bind(1, id);
    if (!q.step())
        throw ValidationError(what + ": unknown due reminder id=" + std::to_string(id));
    return read_reminder(q);
}

void validate(DatabaseManager& db, const DueReminderInput& in) {
    if (in.party_type != "CUSTOMER" && in.party_type != "SUPPLIER")
        throw ValidationError("due_reminder_repository: unknown party_type '" + in.party_type +
                              "'");
    if (trim(in.party_name).empty())
        throw ValidationError("due_reminder_repository: party_name must not be empty");
    if (in.total_amount_cents <= 0)
        throw ValidationError("due_reminder_repository: total_amount_cents must be > 0");
    if (!pos::core::is_iso_date(in.due_date))
        throw ValidationError("due_reminder_repository: invalid due_date '" + in.due_date +
                              "' (expected YYYY-MM-DD)");

    if (in.party_type == "SUPPLIER") {
        if (in.supplier_id <= 0)
            throw ValidationError("due_reminder_repository: SUPPLIER parties need a supplier_id");
        Stmt q(db, "SELECT 1 FROM suppliers WHERE id = ?1");
        q.bind(1, in.supplier_id);
        if (!q.step())
            throw ValidationError("due_reminder_repository: unknown supplier id=" +
                                  std::to_string(in.supplier_id));
    } else if (in.supplier_id != 0) {
        throw ValidationError("due_reminder_repository: CUSTOMER parties cannot link a supplier");
    }
}

} // namespace

std::int64_t DueReminderRepository::create(std::int64_t actor_id, const DueReminderInput& in) {
    const Actor manager = require_manager(db_, actor_id, "due_reminder.create");
    validate(db_, in);

    Transaction tx(db_);

    Stmt ins(db_,
        "INSERT INTO due_reminders (party_type, party_name, supplier_id, reference_code, "
        "                           total_amount_cents, balance_due_cents, due_date, status, notes) "
        "VALUES (?1, ?2, NULLIF(?3,0), NULLIF(?4,''), ?5, ?5, ?6, 'PENDING', NULLIF(?7,''))");
    ins.bind(1, in.party_type);
    ins.bind(2, trim(in.party_name));
    ins.bind(3, in.supplier_id);
    ins.bind(4, trim(in.reference_code));
    ins.bind(5, in.total_amount_cents);
    ins.bind(6, in.due_date);
    ins.bind(7, trim(in.notes));
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    const DueReminder created = load_or_throw(db_, id, "due_reminder_repository: create");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "DUE_REMINDER_CREATED";
    audit.entity_type = "due_reminder";
    audit.entity_id   = id;
    audit.details_json = nlohmann::json{
        {"party_type", created.party_type}, {"party_name", created.party_name},
        {"amount_cents", created.total_amount_cents}, {"due_date", created.due_date}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "due_reminder";
    sync_row.entity_id    = id;
    sync_row.operation    = "CREATE";
    sync_row.payload_json = to_json(created).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

void DueReminderRepository::update(std::int64_t actor_id, std::int64_t reminder_id,
                                   const DueReminderInput& in) {
    const Actor manager = require_manager(db_, actor_id, "due_reminder.update");
    validate(db_, in);

    Transaction tx(db_);
    const DueReminder before = load_or_throw(db_, reminder_id, "due_reminder_repository: update");
    // A fully paid reminder is closed history: only overpayment beyond the
    // total is rejected, other edits are ignored.
    if (before.balance_due_cents == 0) {
        tx.rollback();
        return;
    }
    if (in.total_amount_cents < before.total_amount_cents - before.balance_due_cents)
        throw ValidationError("due_reminder_repository: total is below the amount already paid");
    const bool unchanged = in.party_type == before.party_type &&
                           trim(in.party_name) == before.party_name &&
                           in.supplier_id == before.supplier_id &&
                           trim(in.reference_code) == before.reference_code &&
                           in.total_amount_cents == before.total_amount_cents &&
                           in.due_date == before.due_date && trim(in.notes) == before.notes;
    if (unchanged) {
        tx.rollback();
        return;   // no-op: nothing changed, nothing to record
    }

    // Keep the paid amount fixed: adjust the balance by the delta of the total.
    const std::int64_t balance =
        in.total_amount_cents - (before.total_amount_cents - before.balance_due_cents);

    Stmt upd(db_,
        "UPDATE due_reminders SET party_type = ?2, party_name = ?3, supplier_id = NULLIF(?4,0), "
        "       reference_code = NULLIF(?5,''), total_amount_cents = ?6, "
        "       balance_due_cents = ?7, due_date = ?8, notes = NULLIF(?9,'') "
        "WHERE id = ?1");
    upd.bind(1, reminder_id);
    upd.bind(2, in.party_type);
    upd.bind(3, trim(in.party_name));
    upd.bind(4, in.supplier_id);
    upd.bind(5, trim(in.reference_code));
    upd.bind(6, in.total_amount_cents);
    upd.bind(7, balance);
    upd.bind(8, in.due_date);
    upd.bind(9, trim(in.notes));
    upd.step();
    if (sqlite3_changes(db_.raw()) != 1)
        throw std::runtime_error("due_reminder_repository: update affected no row");

    const DueReminder after = load_or_throw(db_, reminder_id, "due_reminder_repository: update");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "DUE_REMINDER_UPDATED";
    audit.entity_type = "due_reminder";
    audit.entity_id   = reminder_id;
    audit.details_json = nlohmann::json{
        {"total_before", before.total_amount_cents},
        {"total_after", after.total_amount_cents},
        {"due_date_before", before.due_date}, {"due_date_after", after.due_date}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "due_reminder";
    sync_row.entity_id    = reminder_id;
    sync_row.operation    = "UPDATE";
    sync_row.payload_json = to_json(after).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

int DueReminderRepository::mark_overdue(std::int64_t actor_id, const std::string& as_of_date) {
    require_manager(db_, actor_id, "due_reminder.mark_overdue");
    if (!pos::core::is_iso_date(as_of_date))
        throw ValidationError("due_reminder_repository: invalid as_of_date '" + as_of_date + "'");

    Transaction tx(db_);

    // Collect first so each transitioned row gets its own audit + outbox entry.
    std::vector<std::int64_t> ids;
    {
        Stmt q(db_,
            "SELECT id FROM due_reminders WHERE status = 'PENDING' AND due_date < ?1 ORDER BY id");
        q.bind(1, as_of_date);
        while (q.step()) ids.push_back(q.col_i64(0));
    }

    if (ids.empty()) {
        tx.rollback();
        return 0;
    }

    Stmt upd(db_, "UPDATE due_reminders SET status = 'OVERDUE' WHERE id = ?1");
    for (const std::int64_t id : ids) {
        upd.reset();
        upd.bind(1, id);
        upd.step();
    }

    // One summary audit row keeps the activity log readable when many become
    // overdue at once; the outbox carries one UPDATE per reminder so a cloud
    // sync can reconcile each row individually.
    AuditEntry audit;
    audit.user_id     = actor_id;
    audit.action_type = "DUE_REMINDERS_MARKED_OVERDUE";
    audit.entity_type = "due_reminder";
    audit.details_json = nlohmann::json{
        {"count", static_cast<std::int64_t>(ids.size())},
        {"as_of", as_of_date}}.dump();
    const std::int64_t audit_id = write_audit_log(db_, audit);

    for (const std::int64_t id : ids) {
        const DueReminder r = load_or_throw(db_, id, "due_reminder_repository: mark_overdue");
        OutboxEntry sync_row;
        sync_row.entity_type   = "due_reminder";
        sync_row.entity_id     = id;
        sync_row.operation     = "UPDATE";
        sync_row.audit_id      = audit_id;
        sync_row.payload_json  = to_json(r).dump();
        enqueue_outbox(db_, sync_row);
    }

    tx.commit();
    return static_cast<int>(ids.size());
}

std::vector<DueReminder> DueReminderRepository::open(const std::string& as_of_date, int limit) {
    std::vector<DueReminder> out;
    if (limit <= 0) limit = 200;
    Stmt q(db_, std::string("SELECT ") + kReminderCols + " FROM due_reminders r "
                   "WHERE r.status IN ('PENDING','OVERDUE') AND r.balance_due_cents > 0 "
                   "ORDER BY r.due_date, r.id LIMIT ?1");
    q.bind(1, limit);
    (void)as_of_date;   // kept for callers that want to label "due by" in the UI
    while (q.step()) out.push_back(read_reminder(q));
    return out;
}

std::vector<DueReminder> DueReminderRepository::list(bool include_paid, int limit) {
    std::vector<DueReminder> out;
    if (limit <= 0) limit = 500;
    Stmt q(db_, std::string("SELECT ") + kReminderCols + " FROM due_reminders r " +
                   (include_paid ? "" : "WHERE r.status <> 'PAID' ") +
                   "ORDER BY r.due_date, r.id LIMIT ?1");
    q.bind(1, limit);
    while (q.step()) out.push_back(read_reminder(q));
    return out;
}

std::optional<DueReminder> DueReminderRepository::find_by_id(std::int64_t id) {
    Stmt q(db_, std::string("SELECT ") + kReminderCols + " FROM due_reminders r WHERE r.id = ?1");
    q.bind(1, id);
    if (!q.step()) return std::nullopt;
    return read_reminder(q);
}

} // namespace pos::db
