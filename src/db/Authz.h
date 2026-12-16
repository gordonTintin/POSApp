#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <stdexcept>
#include <string>

namespace pos::db {

// The caller is known to the database but lacks the required role.
// Derives from std::logic_error: this is a caller bug / policy violation,
// not an environmental failure, and it is never retryable.
class PermissionDenied : public std::logic_error {
public:
    explicit PermissionDenied(const std::string& what) : std::logic_error(what) {}
};

struct Actor {
    std::int64_t id = 0;
    std::string  username;
    std::string  role;    // "Cashier" | "Manager"

    bool is_manager() const { return role == "Manager"; }
};

// Loads the acting user. Throws PermissionDenied when the id is unknown or the
// user is inactive: an unknown actor must never be treated as admin.
Actor load_actor(DatabaseManager& db, std::int64_t user_id);

// Authorization is enforced here, in the data layer, so it holds regardless of
// which UI (or script) calls the repository. The UI only mirrors these checks.
//
//   require_manager(db, user_id, action) -> Actor
//       Authorization.PermissionDenied unless the user exists, is active and
//       has role 'Manager'. `action` appears in the error message.
//
//   require_user(db, user_id, action) -> Actor
//       Authorization.PermissionDenied unless the user exists and is active.
Actor require_manager(DatabaseManager& db, std::int64_t user_id, const std::string& action);
Actor require_user(DatabaseManager& db, std::int64_t user_id, const std::string& action);

} // namespace pos::db
