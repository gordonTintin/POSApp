#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pos::db {

// One audit_logs row, for the Activity Log page.
struct AuditRow {
    std::int64_t id = 0;
    std::int64_t user_id = 0;        // 0 when the writer had no actor
    std::string  username;           // "" when unlinked
    std::string  action_type;
    std::string  entity_type;
    std::int64_t entity_id = 0;
    std::string  details_json;
    std::string  created_at;
};

// Filters for AuditLogRepository::list(); empty strings mean "any".
struct AuditFilter {
    std::string from_date;     // YYYY-MM-DD (UTC), optional
    std::string to_date;       // YYYY-MM-DD (UTC), optional; inclusive
    std::string username;      // exact match, optional
    std::string action_type;   // exact match, optional
    std::string entity_type;   // exact match, optional
};

// Read-only access to the audit trail written by every repository.
class AuditLogRepository {
public:
    explicit AuditLogRepository(DatabaseManager& db) : db_(db) {}

    std::vector<AuditRow> list(const AuditFilter& filter, int limit = 500);

    // Distinct values for the filter combos, newest data first.
    std::vector<std::string> distinct_usernames(int limit = 200);
    std::vector<std::string> distinct_action_types(int limit = 200);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
