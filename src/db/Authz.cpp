#include "Authz.h"

#include "Stmt.h"

namespace pos::db {
namespace {

// Throws PermissionDenied rather than returning nullopt so callers cannot
// accidentally treat "unknown user" as "allowed".
std::string role_of(DatabaseManager& db, std::int64_t user_id, bool& active) {
    Stmt q(db,
        "SELECT username, role, is_active FROM users WHERE id = ?1");
    q.bind(1, user_id);
    if (!q.step())
        throw PermissionDenied("unknown user id=" + std::to_string(user_id));
    active = q.col_i64(2) != 0;
    return q.col_text(1);
}

std::string describe(std::int64_t user_id) {
    return "user id=" + std::to_string(user_id);
}

} // namespace

Actor load_actor(DatabaseManager& db, std::int64_t user_id) {
    Stmt q(db,
        "SELECT username, role, is_active FROM users WHERE id = ?1");
    q.bind(1, user_id);
    if (!q.step())
        throw PermissionDenied("unknown user id=" + std::to_string(user_id));

    Actor a;
    a.id       = user_id;
    a.username = q.col_text(0);
    a.role     = q.col_text(1);
    if (q.col_i64(2) == 0)
        throw PermissionDenied("inactive user '" + a.username + "'");
    return a;
}

Actor require_user(DatabaseManager& db, std::int64_t user_id, const std::string& action) {
    try {
        return load_actor(db, user_id);
    } catch (const PermissionDenied& ex) {
        throw PermissionDenied(action + ": " + ex.what());
    }
}

Actor require_manager(DatabaseManager& db, std::int64_t user_id, const std::string& action) {
    const Actor actor = require_user(db, user_id, action);
    if (actor.role != "Manager")
        throw PermissionDenied(action + ": Manager role required (" + actor.username +
                              " is " + actor.role + ")");
    return actor;
}

} // namespace pos::db
