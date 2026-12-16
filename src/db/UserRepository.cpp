#include "UserRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"
#include "core/Credentials.h"
#include "core/PinHash.h"
#include "core/Timestamps.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

constexpr const char* kUserCols =
    "id, username, role, is_active, COALESCE(created_at,''), COALESCE(last_login_at,''), "
    "COALESCE(must_change_pin, 0)";

User read_user(Stmt& q) {
    User u;
    u.id            = q.col_i64(0);
    u.username      = q.col_text(1);
    u.role          = q.col_text(2);
    u.is_active     = q.col_i64(3) != 0;
    u.created_at        = q.col_text(4);
    u.last_login_at     = q.col_text(5);
    u.must_change_pin   = q.col_i64(6) != 0;
    return u;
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

bool valid_role(const std::string& role) {
    return std::find(std::begin(kRoles), std::end(kRoles), role) != std::end(kRoles);
}

std::string require_role(const std::string& role) {
    if (!valid_role(role))
        throw ValidationError("user_repository: unknown role '" + role +
                              "' (expected Cashier or Manager)");
    return role;
}

void ensure_valid_pin(const std::string& pin) {
    if (!pos::core::is_valid_pin(pin))
        throw ValidationError("user_repository: PIN must be " +
                              std::to_string(pos::core::kMinPinLength) + "-" +
                              std::to_string(pos::core::kMaxPinLength) +
                              " characters, contain a digit and not be a single repeated "
                              "character");
}

std::string require_username(const std::string& raw) {
    const std::string name = trim(raw);
    if (!pos::core::is_valid_username(name))
        throw ValidationError("user_repository: invalid username '" + name +
                              "' (3-32 characters of A-Z, a-z, 0-9, '.', '_', '-')");
    return name;
}

void ensure_username_free(DatabaseManager& db, const std::string& name, std::int64_t exclude_id) {
    Stmt q(db, "SELECT id FROM users WHERE username = ?1 AND id <> ?2");
    q.bind(1, name);
    q.bind(2, exclude_id);
    if (q.step())
        throw ValidationError("user_repository: username '" + name + "' is already taken");
}

} // namespace

std::optional<User> UserRepository::find_by_username(const std::string& username) {
    Stmt q(db_, std::string("SELECT ") + kUserCols + " FROM users WHERE username = ?1");
    q.bind(1, username);
    if (!q.step()) return std::nullopt;
    return read_user(q);
}

std::optional<User> UserRepository::find_by_id(std::int64_t user_id) {
    Stmt q(db_, std::string("SELECT ") + kUserCols + " FROM users WHERE id = ?1");
    q.bind(1, user_id);
    if (!q.step()) return std::nullopt;
    return read_user(q);
}

std::optional<User> UserRepository::authenticate(const std::string& username,
                                                 const std::string& pin) {
    Stmt q(db_, std::string("SELECT ") + kUserCols + ", password_hash FROM users WHERE username = ?1");
    q.bind(1, username);
    if (!q.step()) return std::nullopt;

    const User user = read_user(q);
    if (!user.is_active) return std::nullopt;

    // The digest is column 7; columns 0-6 are the kUserCols fields. The
    // verification is constant-time and accepts both the PBKDF2 format and the
    // legacy SHA-256 hex, so existing databases keep working.
    const std::string stored = q.col_text(7);
    const pos::core::PinVerifyResult check = pos::core::verify_pin_reporting(pin, stored);
    if (!check.valid) return std::nullopt;

    // Upgrade a legacy digest to the salted KDF on the first successful login.
    // Best-effort: a failed upgrade must not block a valid sign-in.
    if (check.legacy) {
        try {
            Stmt upd(db_, "UPDATE users SET password_hash = ?2 WHERE id = ?1");
            upd.bind(1, user.id);
            upd.bind(2, pos::core::hash_pin(pin));
            upd.step();
        } catch (const std::exception&) {
            // Keep the legacy hash; the next login retries the upgrade.
        }
    }

    return user;
}

void UserRepository::record_login(std::int64_t user_id) {
    const Actor actor = require_user(db_, user_id, "user.record_login");

    Transaction tx(db_);
    Stmt upd(db_, "UPDATE users SET last_login_at = ?2 WHERE id = ?1");
    upd.bind(1, actor.id);
    upd.bind(2, pos::core::iso_now());
    upd.step();

    AuditEntry audit;
    audit.user_id     = actor.id;
    audit.username    = actor.username;
    audit.action_type = "USER_LOGIN";
    audit.entity_type = "user";
    audit.entity_id   = actor.id;
    audit.details_json = nlohmann::json{{"role", actor.role}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "user";
    sync_row.entity_id    = actor.id;
    sync_row.operation    = "UPDATE";
    sync_row.entity_key   = "user:" + std::to_string(actor.id) + ":last_login";
    sync_row.payload_json = nlohmann::json{
        {"user_id", actor.id}, {"last_login_at", pos::core::iso_now()}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

void UserRepository::change_pin(std::int64_t actor_id,
                                std::int64_t target_user_id,
                                const std::string& new_pin) {
    write_pin(actor_id, target_user_id, new_pin, /*manager_override=*/false);
}

void UserRepository::reset_pin(std::int64_t manager_id,
                               std::int64_t target_user_id,
                               const std::string& new_pin) {
    write_pin(manager_id, target_user_id, new_pin, /*manager_override=*/true);
}

void UserRepository::write_pin(std::int64_t actor_id,
                               std::int64_t target_user_id,
                               const std::string& new_pin,
                               bool manager_override) {
    // Validation before the transaction: a bad PIN must not take the write
    // lock on the live ledger.
    ensure_valid_pin(new_pin);

    const std::string action = manager_override ? "reset_pin" : "change_pin";

    // Authorization before the transaction for the same reason.
    const Actor actor = manager_override
                            ? require_manager(db_, actor_id, action)
                            : require_user(db_, actor_id, action);

    Transaction tx(db_);

    if (!manager_override && actor_id != target_user_id)
        throw PermissionDenied(action + ": users may only change their own PIN");

    std::string target_username;
    {
        Stmt q(db_, "SELECT username FROM users WHERE id = ?1");
        q.bind(1, target_user_id);
        if (!q.step())
            throw PermissionDenied(action + ": unknown user id=" +
                                   std::to_string(target_user_id));
        target_username = q.col_text(0);
    }

    {
        // Choosing a PIN clears the must-change flag: the seeded default is gone.
        Stmt s(db_, "UPDATE users SET password_hash = ?2, must_change_pin = 0 WHERE id = ?1");
        s.bind(1, target_user_id);
        s.bind(2, pos::core::hash_pin(new_pin));
        s.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw PermissionDenied(action + ": unknown user id=" +
                                   std::to_string(target_user_id));
    }

    AuditEntry audit;
    audit.user_id      = actor.id;
    audit.username     = actor.username;
    audit.action_type  = manager_override ? "USER_PIN_RESET" : "USER_PIN_CHANGED";
    audit.entity_type  = "user";
    audit.entity_id    = target_user_id;
    audit.details_json = nlohmann::json{
        {"target_username", target_username},
        {"self_service",    !manager_override}}.dump();

    // The PIN hash itself (KDF or legacy digest) is never written to the audit
    // log or the outbox; both only record the field name and actor.
    OutboxEntry sync_row;
    sync_row.entity_type  = "user";
    sync_row.entity_id    = target_user_id;
    sync_row.operation    = "UPDATE";
    sync_row.entity_key   = "user:" + std::to_string(target_user_id) + ":pin";
    sync_row.payload_json = nlohmann::json{
        {"user_id",    target_user_id},
        {"username",   target_username},
        {"field",      "password_hash"},
        {"changed_by", actor.id}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

// ---------------------------------------------------------------------------
// User management
// ---------------------------------------------------------------------------
std::vector<User> UserRepository::list(bool include_inactive) {
    std::vector<User> out;
    Stmt q(db_, std::string("SELECT ") + kUserCols + " FROM users " +
                   (include_inactive ? "" : "WHERE is_active = 1 ") +
                   "ORDER BY username");
    while (q.step()) out.push_back(read_user(q));
    return out;
}

std::int64_t UserRepository::create_user(std::int64_t manager_id,
                                         const std::string& username,
                                         const std::string& pin,
                                         const std::string& role) {
    const Actor manager = require_manager(db_, manager_id, "user.create");
    const std::string name = require_username(username);
    const std::string clean_role = require_role(role);
    ensure_valid_pin(pin);

    Transaction tx(db_);
    ensure_username_free(db_, name, 0);

    Stmt ins(db_,
        "INSERT INTO users (username, password_hash, role, is_active, created_at) "
        "VALUES (?1, ?2, ?3, 1, ?4)");
    ins.bind(1, name);
    ins.bind(2, pos::core::hash_pin(pin));
    ins.bind(3, clean_role);
    ins.bind(4, pos::core::iso_now());
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "USER_CREATED";
    audit.entity_type = "user";
    audit.entity_id   = id;
    audit.details_json = nlohmann::json{
        {"username", name}, {"role", clean_role}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "user";
    sync_row.entity_id    = id;
    sync_row.operation    = "CREATE";
    sync_row.payload_json = nlohmann::json{
        {"id", id}, {"username", name}, {"role", clean_role}, {"is_active", true}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

void UserRepository::ensure_not_last_manager(DatabaseManager& db, std::int64_t user_id,
                                             const std::string& action) {
    // Would the row's current state be the only active Manager? If another
    // active Manager exists, the change is always safe.
    Stmt others(db, "SELECT COUNT(*) FROM users WHERE role = 'Manager' AND is_active = 1 AND id <> ?1");
    others.bind(1, user_id);
    if (others.step() && others.col_i64(0) > 0) return;

    Stmt target(db, "SELECT role, is_active FROM users WHERE id = ?1");
    target.bind(1, user_id);
    if (target.step() && target.col_text(0) == "Manager" && target.col_i64(1) != 0)
        throw ValidationError("user_repository: " + action +
                              " would leave no active Manager");
}

void UserRepository::ensure_update_keeps_a_manager(DatabaseManager& db, std::int64_t user_id,
                                                   const std::string& new_role,
                                                   const std::string& action) {
    // A user who is not currently an active Manager cannot reduce the count.
    Stmt target(db, "SELECT role, is_active FROM users WHERE id = ?1");
    target.bind(1, user_id);
    if (!target.step()) return;
    if (new_role == "Manager" || target.col_i64(1) == 0) return;
    ensure_not_last_manager(db, user_id, action);
}

void UserRepository::update_user(std::int64_t manager_id, std::int64_t user_id,
                                 const std::string& username, const std::string& role) {
    const Actor manager = require_manager(db_, manager_id, "user.update");
    const std::string name = require_username(username);
    const std::string clean_role = require_role(role);

    Transaction tx(db_);
    const auto before = find_by_id(user_id);
    if (!before)
        throw ValidationError("user_repository: update: unknown user id=" +
                              std::to_string(user_id));
    ensure_username_free(db_, name, user_id);

    ensure_update_keeps_a_manager(db_, user_id, clean_role, "user.update");

    Stmt upd(db_, "UPDATE users SET username = ?2, role = ?3 WHERE id = ?1");
    upd.bind(1, user_id);
    upd.bind(2, name);
    upd.bind(3, clean_role);
    upd.step();
    if (sqlite3_changes(db_.raw()) != 1)
        throw std::runtime_error("user_repository: update affected no row");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "USER_UPDATED";
    audit.entity_type = "user";
    audit.entity_id   = user_id;
    audit.details_json = nlohmann::json{
        {"username_before", before->username}, {"username_after", name},
        {"role_before", before->role}, {"role_after", clean_role}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "user";
    sync_row.entity_id    = user_id;
    sync_row.operation    = "UPDATE";
    sync_row.entity_key   = "user:" + std::to_string(user_id);
    sync_row.payload_json = nlohmann::json{
        {"id", user_id}, {"username", name}, {"role", clean_role},
        {"is_active", before->is_active}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

void UserRepository::set_active(std::int64_t manager_id, std::int64_t user_id, bool active) {
    const Actor manager = require_manager(db_, manager_id, "user.set_active");

    Transaction tx(db_);
    const auto before = find_by_id(user_id);
    if (!before)
        throw ValidationError("user_repository: set_active: unknown user id=" +
                              std::to_string(user_id));
    if (before->is_active == active) {
        tx.rollback();
        return;   // no-op: nothing changed, nothing to record
    }
    if (!active)
        ensure_not_last_manager(db_, user_id, "user.set_active");

    Stmt upd(db_, "UPDATE users SET is_active = ?2 WHERE id = ?1");
    upd.bind(1, user_id);
    upd.bind(2, active ? 1 : 0);
    upd.step();
    if (sqlite3_changes(db_.raw()) != 1)
        throw std::runtime_error("user_repository: set_active affected no row");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = active ? "USER_ACTIVATED" : "USER_DEACTIVATED";
    audit.entity_type = "user";
    audit.entity_id   = user_id;
    audit.details_json = nlohmann::json{
        {"username", before->username}, {"is_active", active}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "user";
    sync_row.entity_id    = user_id;
    sync_row.operation    = "UPDATE";
    sync_row.entity_key   = "user:" + std::to_string(user_id);
    sync_row.payload_json = nlohmann::json{
        {"id", user_id}, {"username", before->username}, {"role", before->role},
        {"is_active", active}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

} // namespace pos::db
