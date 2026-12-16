#include "AuditLog.h"

#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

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

std::string required_field(const char* field, const std::string& raw) {
    std::string value = trim(raw);
    if (value.empty())
        throw std::invalid_argument(std::string("write_audit_log: ") + field +
                                    " must not be empty");
    return value;
}

std::string normalise_details(const std::string& raw) {
    const std::string text = trim(raw);
    if (text.empty()) return "{}";

    try {
        const auto parsed = nlohmann::json::parse(text);
        if (!parsed.is_object())
            throw std::invalid_argument(
                "write_audit_log: details_json must be a JSON object");
        return parsed.dump();
    } catch (const std::invalid_argument&) {
        throw;
    } catch (const std::exception& ex) {
        throw std::invalid_argument(
            std::string("write_audit_log: details_json is not valid JSON: ") + ex.what());
    }
}

} // namespace

std::int64_t write_audit_log(DatabaseManager& db, const AuditEntry& entry) {
    if (!in_transaction(db))
        throw std::logic_error(
            "write_audit_log: no active transaction; the audit row must commit "
            "atomically with its ledger change");

    if (entry.user_id < 0)
        throw std::invalid_argument("write_audit_log: user_id must not be negative");
    if (entry.entity_id < 0)
        throw std::invalid_argument("write_audit_log: entity_id must not be negative");

    const std::string action_type = required_field("action_type", entry.action_type);
    const std::string entity_type = required_field("entity_type", entry.entity_type);
    const std::string details     = normalise_details(entry.details_json);

    Stmt stmt(db,
        "INSERT INTO audit_logs "
        "    (user_id, username, action_type, entity_type, entity_id, details_json) "
        "VALUES (NULLIF(?1, 0), NULLIF(?2, ''), ?3, ?4, NULLIF(?5, 0), ?6)");
    stmt.bind(1, entry.user_id);
    stmt.bind(2, entry.username);
    stmt.bind(3, action_type);
    stmt.bind(4, entity_type);
    stmt.bind(5, entry.entity_id);
    stmt.bind(6, details);
    stmt.step();

    return sqlite3_last_insert_rowid(db.raw());
}

} // namespace pos::db
