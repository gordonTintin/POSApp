#include "Outbox.h"

#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::string normalise_operation(const std::string& raw) {
    std::string operation = trim(raw);
    std::transform(operation.begin(), operation.end(), operation.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

    if (operation != "CREATE" && operation != "UPDATE" && operation != "DELETE")
        throw std::invalid_argument(
            "enqueue_outbox: operation must be CREATE, UPDATE or DELETE (got \"" +
            raw + "\")");
    return operation;
}

std::string normalise_payload(const std::string& raw) {
    const std::string text = trim(raw);
    if (text.empty()) return "{}";

    try {
        const auto parsed = nlohmann::json::parse(text);
        if (!parsed.is_object())
            throw std::invalid_argument(
                "enqueue_outbox: payload_json must be a JSON object");
        return parsed.dump();
    } catch (const std::invalid_argument&) {
        throw;
    } catch (const std::exception& ex) {
        throw std::invalid_argument(
            std::string("enqueue_outbox: payload_json is not valid JSON: ") + ex.what());
    }
}

// Fully validated, normalised copy of an OutboxEntry.
struct NormalisedOutbox {
    std::string  entity_type;
    std::int64_t entity_id = 0;
    std::string  operation;
    std::string  payload_json;
    std::string  entity_key;
    std::int64_t audit_id = 0;
};

NormalisedOutbox normalise(const OutboxEntry& entry) {
    NormalisedOutbox out;
    out.entity_type = trim(entry.entity_type);
    if (out.entity_type.empty())
        throw std::invalid_argument("enqueue_outbox: entity_type must not be empty");
    if (entry.entity_id <= 0)
        throw std::invalid_argument("enqueue_outbox: entity_id must be positive");
    if (entry.audit_id < 0)
        throw std::invalid_argument("enqueue_outbox: audit_id must not be negative");

    out.entity_id   = entry.entity_id;
    out.operation   = normalise_operation(entry.operation);
    out.payload_json = normalise_payload(entry.payload_json);
    out.entity_key  = trim(entry.entity_key);
    if (out.entity_key.empty())
        out.entity_key = default_entity_key(out.entity_type, out.entity_id);
    out.audit_id    = entry.audit_id;
    return out;
}

std::int64_t insert_row(DatabaseManager& db, const NormalisedOutbox& entry) {
    Stmt stmt(db,
        "INSERT INTO sync_queue "
        "    (entity_type, entity_id, operation, payload_json, entity_key, audit_id) "
        "VALUES (?1, ?2, ?3, ?4, ?5, NULLIF(?6, 0))");
    stmt.bind(1, entry.entity_type);
    stmt.bind(2, entry.entity_id);
    stmt.bind(3, entry.operation);
    stmt.bind(4, entry.payload_json);
    stmt.bind(5, entry.entity_key);
    stmt.bind(6, entry.audit_id);
    stmt.step();
    return sqlite3_last_insert_rowid(db.raw());
}

} // namespace

std::string default_entity_key(const std::string& entity_type, std::int64_t entity_id) {
    return entity_type + ":" + std::to_string(entity_id);
}

std::int64_t enqueue_outbox(DatabaseManager& db, const OutboxEntry& entry) {
    if (!in_transaction(db))
        throw std::logic_error(
            "enqueue_outbox: no active transaction; the outbox row must commit "
            "atomically with its ledger change");

    return insert_row(db, normalise(entry));
}

AuditOutboxResult write_audit_and_enqueue(DatabaseManager& db,
                                          const AuditEntry& audit,
                                          const OutboxEntry& outbox) {
    if (!in_transaction(db))
        throw std::logic_error(
            "write_audit_and_enqueue: no active transaction; audit and outbox "
            "rows must commit atomically with the ledger change");

    // Validate the outbox entry before touching the database so a bad payload
    // cannot leave an orphan audit row behind.
    NormalisedOutbox normalised = normalise(outbox);

    const std::int64_t audit_id = write_audit_log(db, audit);
    normalised.audit_id = audit_id;

    AuditOutboxResult result;
    result.audit_id  = audit_id;
    result.outbox_id = insert_row(db, normalised);
    result.entity_key = normalised.entity_key;
    return result;
}

} // namespace pos::db
