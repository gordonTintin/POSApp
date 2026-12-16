#pragma once

#include "AuditLog.h"
#include "DatabaseManager.h"

#include <cstdint>
#include <string>

namespace pos::db {

// One pending sync operation.
//
// `entity_key` is the stable business key the cloud worker deduplicates on.
// When left empty it defaults to "<entity_type>:<entity_id>". `audit_id`
// links the outbox row back to the activity log entry that caused it; 0
// means "not linked" and is stored as SQL NULL.
struct OutboxEntry {
    std::string  entity_type;
    std::int64_t entity_id = 0;
    std::string  operation;              // CREATE | UPDATE | DELETE
    std::string  payload_json = "{}";    // JSON object
    std::string  entity_key;             // empty -> "<entity_type>:<entity_id>"
    std::int64_t audit_id = 0;
};

// Result of the combined audit + outbox write, so callers can assert on (or
// log) the exact IDs that were linked.
struct AuditOutboxResult {
    std::int64_t audit_id   = 0;
    std::int64_t outbox_id  = 0;
    std::string  entity_key;
};

std::string default_entity_key(const std::string& entity_type, std::int64_t entity_id);

// Enqueues one sync_queue row inside the caller's active transaction.
//
// Fails fast instead of committing outside the ledger change:
//   * std::logic_error      when no transaction is active
//   * std::invalid_argument for an empty entity type, non-positive entity id,
//                           unknown operation, or non-object JSON payload
//   * std::runtime_error    when SQLite rejects the insert
//
// Returns the new sync_queue.id.
std::int64_t enqueue_outbox(DatabaseManager& db, const OutboxEntry& entry);

// Writes the audit row and its outbox row in one call, linking
// sync_queue.audit_id to the returned audit_logs.id and filling in the
// default entity key. Both rows belong to the caller's transaction, so they
// commit or roll back together with the ledger change. Outbox validation runs
// before the audit insert, so a bad outbox entry leaves no audit row behind.
AuditOutboxResult write_audit_and_enqueue(DatabaseManager& db,
                                          const AuditEntry& audit,
                                          const OutboxEntry& outbox);

} // namespace pos::db
