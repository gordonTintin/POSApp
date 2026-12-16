#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <string>

namespace pos::db {

// One business event for the activity log.
//
// `user_id == 0` and `entity_id == 0` mean "not applicable" and are stored as
// SQL NULL (never as a fake row 0 which would violate the foreign keys).
// `details_json` must be a JSON object; an empty string is normalised to `{}`.
struct AuditEntry {
    std::int64_t user_id = 0;
    std::string  username;
    std::string  action_type;          // e.g. SALE_CREATED, STOCK_ADJUSTED
    std::string  entity_type;          // e.g. sale, product, user
    std::int64_t entity_id = 0;
    std::string  details_json = "{}";
};

// Writes one audit_logs row inside the caller's active transaction.
//
// Fails fast instead of silently committing outside the ledger change:
//   * std::logic_error      when no transaction is active
//   * std::invalid_argument for empty action/entity types or invalid JSON
//   * std::runtime_error    when SQLite rejects the insert
//
// Returns the new audit_logs.id, which can be linked from sync_queue.audit_id.
std::int64_t write_audit_log(DatabaseManager& db, const AuditEntry& entry);

} // namespace pos::db
