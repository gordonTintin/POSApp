#include "AuditLogRepository.h"

#include "Stmt.h"
#include "core/Timestamps.h"

#include <string>

namespace pos::db {
namespace {

// Fetch a column that may be NULL (entity_id) as "no id".
std::int64_t col_i64_or_zero(Stmt& q, int col) {
    return q.col_i64(col);
}

} // namespace

std::vector<AuditRow> AuditLogRepository::list(const AuditFilter& filter, int limit) {
    std::vector<AuditRow> out;
    if (limit <= 0) limit = 500;

    std::string sql =
        "SELECT a.id, COALESCE(a.user_id,0), COALESCE(a.username,''), a.action_type, "
        "       a.entity_type, COALESCE(a.entity_id,0), COALESCE(a.details_json,''), a.created_at "
        "FROM audit_logs a WHERE 1=1";
    // Parameter slots are allocated in order; each local bind index is stable.
    int next = 1;
    int from_idx = 0, to_idx = 0, user_idx = 0, action_idx = 0, entity_idx = 0;
    if (!filter.from_date.empty()) {
        sql += " AND a.created_at >= ?" + std::to_string(next);
        from_idx = next++;
    }
    if (!filter.to_date.empty()) {
        // Inclusive end of day: the UTC range is [to_date, to_date + 1 day).
        if (pos::core::is_iso_date(filter.to_date)) {
            sql += " AND a.created_at < strftime('%Y-%m-%dT%H:%M:%fZ', date(?" +
                   std::to_string(next) + ", '+1 day'))";
        } else {
            sql += " AND a.created_at < ?" + std::to_string(next);
        }
        to_idx = next++;
    }
    if (!filter.username.empty()) {
        sql += " AND a.username = ?" + std::to_string(next);
        user_idx = next++;
    }
    if (!filter.action_type.empty()) {
        sql += " AND a.action_type = ?" + std::to_string(next);
        action_idx = next++;
    }
    if (!filter.entity_type.empty()) {
        sql += " AND a.entity_type = ?" + std::to_string(next);
        entity_idx = next++;
    }
    sql += " ORDER BY a.id DESC LIMIT ?" + std::to_string(next);

    Stmt q(db_, sql);
    if (from_idx)  q.bind(from_idx, filter.from_date);
    if (to_idx)    q.bind(to_idx, filter.to_date);
    if (user_idx)  q.bind(user_idx, filter.username);
    if (action_idx) q.bind(action_idx, filter.action_type);
    if (entity_idx) q.bind(entity_idx, filter.entity_type);
    q.bind(next, limit);

    while (q.step()) {
        AuditRow r;
        r.id           = q.col_i64(0);
        r.user_id      = q.col_i64(1);
        r.username     = q.col_text(2);
        r.action_type  = q.col_text(3);
        r.entity_type  = q.col_text(4);
        r.entity_id    = col_i64_or_zero(q, 5);
        r.details_json = q.col_text(6);
        r.created_at   = q.col_text(7);
        out.push_back(r);
    }
    return out;
}

std::vector<std::string> AuditLogRepository::distinct_usernames(int limit) {
    std::vector<std::string> out;
    if (limit <= 0) limit = 200;
    Stmt q(db_,
        "SELECT username FROM audit_logs WHERE username IS NOT NULL AND username <> '' "
        "GROUP BY username ORDER BY MAX(id) DESC LIMIT ?1");
    q.bind(1, limit);
    while (q.step()) out.push_back(q.col_text(0));
    return out;
}

std::vector<std::string> AuditLogRepository::distinct_action_types(int limit) {
    std::vector<std::string> out;
    if (limit <= 0) limit = 200;
    Stmt q(db_,
        "SELECT action_type FROM audit_logs GROUP BY action_type "
        "ORDER BY MAX(id) DESC LIMIT ?1");
    q.bind(1, limit);
    while (q.step()) out.push_back(q.col_text(0));
    return out;
}

} // namespace pos::db
