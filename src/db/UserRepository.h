#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct User {
    std::int64_t id = 0;
    std::string  username;
    std::string  role;   // "Cashier" | "Manager"
    bool         is_active  = true;
    std::string  created_at;
    std::string  last_login_at;
    // B4 (schema v17): the seeded admin must choose a new PIN at first sign-in.
    // The App routes such a user straight to My Account and disables the rail
    // until the PIN changes (which clears the flag).
    bool         must_change_pin = false;

    bool is_manager() const { return role == "Manager"; }
};

// Role names as stored in users.role (CHECK constraint).
inline constexpr const char* kRoles[] = {"Cashier", "Manager"};

class UserRepository {
public:
    explicit UserRepository(DatabaseManager& db) : db_(db) {}

    // --- session ------------------------------------------------------------
    // Verifies the PIN (salted PBKDF2-HMAC-SHA256, legacy SHA-256 hex accepted)
    // in constant time. Returns std::nullopt for unknown users, inactive users
    // or a bad PIN. A legacy digest is upgraded to the KDF format on the first
    // successful login.
    std::optional<User> authenticate(const std::string& username,
                                     const std::string& pin);

    // Pins the login: sets users.last_login_at and writes a USER_LOGIN audit
    // row in one transaction. Any authenticated user may record their own login.
    void record_login(std::int64_t user_id);

    std::optional<User> find_by_username(const std::string& username);
    std::optional<User> find_by_id(std::int64_t user_id);

    // --- PIN management -----------------------------------------------------
    // Self-service PIN change: `actor_id` may only change their own PIN.
    // Atomic: BEGIN IMMEDIATE, users UPDATE, audit_logs row and sync_queue row.
    void change_pin(std::int64_t actor_id, std::int64_t target_user_id,
                    const std::string& new_pin);

    // Manager override (e.g. forgotten PIN), audited as USER_PIN_RESET.
    void reset_pin(std::int64_t manager_id, std::int64_t target_user_id,
                   const std::string& new_pin);

    void change_pin(std::int64_t actor_id, const std::string& new_pin) {
        change_pin(actor_id, actor_id, new_pin);
    }

    // --- management (manager-only) -----------------------------------------
    std::vector<User> list(bool include_inactive = true);

    // Creates an active user with the given PIN and role.
    std::int64_t create_user(std::int64_t manager_id, const std::string& username,
                             const std::string& pin, const std::string& role);

    // Rename and/or change role. A manager cannot demote or deactivate the
    // last active manager (otherwise nobody could ever authorise again).
    void update_user(std::int64_t manager_id, std::int64_t user_id,
                     const std::string& username, const std::string& role);

    void set_active(std::int64_t manager_id, std::int64_t user_id, bool active);

private:
    void write_pin(std::int64_t actor_id,
                   std::int64_t target_user_id,
                   const std::string& new_pin,
                   bool manager_override);

    void ensure_not_last_manager(DatabaseManager& db, std::int64_t user_id,
                                 const std::string& action);

    void ensure_update_keeps_a_manager(DatabaseManager& db, std::int64_t user_id,
                                       const std::string& new_role,
                                       const std::string& action);

    DatabaseManager& db_;
};

} // namespace pos::db
