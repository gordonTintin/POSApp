#include "SettingsRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

struct ValidationError : std::invalid_argument {
    explicit ValidationError(const std::string& what) : std::invalid_argument(what) {}
};

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

// Keys are derived identifiers; restrict them so they stay safe in the outbox
// entity_key ("setting:<key>").
std::string require_key(const std::string& key) {
    const std::string k = trim(key);
    if (k.empty())
        throw ValidationError("settings_repository: key must not be empty");
    for (char c : k) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok)
            throw ValidationError("settings_repository: key '" + k +
                                  "' may only contain letters, digits, '_', '.' and '-'");
    }
    return k;
}

bool parse_i64(const std::string& text, std::int64_t& out) {
    const std::string t = trim(text);
    if (t.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const long long v = std::strtoll(t.c_str(), &end, 10);
    if (errno == ERANGE || end == t.c_str() || *end != '\0') return false;
    out = static_cast<std::int64_t>(v);
    return true;
}

// Sequence number for sync_queue.entity_id: app_settings has no numeric id.
// A stable positive FNV-1a hash of the key gives the row a stable identity for
// sync/dedup without creating collisions with other entity types.
std::int64_t key_entity_id(const std::string& key) {
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : key) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return static_cast<std::int64_t>(h & 0x7FFFFFFFFFFFFFFFull);
}

const char* const kKnownKeys[] = {
    "shop_name", "shop_address", "shop_phone", "default_tax_bps", "currency_label",
    "receipt_header", "receipt_footer", "receipt_path", "printer_path",
    "low_stock_threshold", "csv_export_path", "vat_number", "business_pin"};

} // namespace

std::vector<std::string> SettingsRepository::known_keys() {
    return std::vector<std::string>(std::begin(kKnownKeys), std::end(kKnownKeys));
}

std::vector<Setting> SettingsRepository::all() {
    std::vector<Setting> out;
    Stmt q(db_, "SELECT key, value FROM app_settings ORDER BY key");
    while (q.step()) out.push_back({q.col_text(0), q.col_text(1)});
    return out;
}

std::optional<std::string> SettingsRepository::get(const std::string& key) {
    Stmt q(db_, "SELECT value FROM app_settings WHERE key = ?1");
    q.bind(1, key);
    if (!q.step()) return std::nullopt;
    return q.col_text(0);
}

std::int64_t SettingsRepository::get_int(const std::string& key, std::int64_t fallback) {
    const auto raw = get(key);
    std::int64_t value = 0;
    if (!raw || !parse_i64(*raw, value)) return fallback;
    return value;
}

std::string SettingsRepository::get_text(const std::string& key, const std::string& fallback) {
    const auto raw = get(key);
    return raw ? *raw : fallback;
}

void SettingsRepository::set(std::int64_t actor_id, const std::string& key,
                             const std::string& value) {
    write(actor_id, key, value);
}

void SettingsRepository::set_int(std::int64_t actor_id, const std::string& key,
                                 std::int64_t value) {
    // Validate numeric ranges for the settings that have them.
    if (key == "default_tax_bps" && (value < 0 || value > 10000))
        throw ValidationError("settings_repository: default_tax_bps must be within 0..10000");
    if (key == "low_stock_threshold" && value < 0)
        throw ValidationError("settings_repository: low_stock_threshold must be >= 0");
    write(actor_id, key, std::to_string(value));
}

void SettingsRepository::write(std::int64_t actor_id, const std::string& key,
                               const std::string& value) {
    const Actor manager = require_manager(db_, actor_id, "settings.set");
    const std::string clean_key = require_key(key);
    const std::string clean_value = trim(value);

    Transaction tx(db_);

    const auto before = get(clean_key);
    if (before && *before == clean_value) {
        tx.rollback();
        return;   // no-op: same value, nothing to record
    }

    Stmt upsert(db_,
        "INSERT INTO app_settings (key, value) VALUES (?1, ?2) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    upsert.bind(1, clean_key);
    upsert.bind(2, clean_value);
    upsert.step();

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = before ? "SETTING_UPDATED" : "SETTING_CREATED";
    audit.entity_type = "setting";
    audit.entity_id   = 0;   // app_settings is keyed by TEXT, see entity_key
    audit.details_json = nlohmann::json{
        {"key", clean_key}, {"value_before", before ? *before : std::string()},
        {"value_after", clean_value}}.dump();
    const std::int64_t audit_id = write_audit_log(db_, audit);

    const std::int64_t entity_id = key_entity_id(clean_key);
    OutboxEntry sync_row;
    sync_row.entity_type  = "setting";
    sync_row.entity_id    = entity_id;
    sync_row.operation    = before ? "UPDATE" : "CREATE";
    sync_row.entity_key   = "setting:" + clean_key;
    sync_row.audit_id     = audit_id;
    sync_row.payload_json = nlohmann::json{
        {"key", clean_key}, {"value", clean_value}}.dump();
    enqueue_outbox(db_, sync_row);

    // Fill in the audit's entity id now that the stable key id is known, so
    // audit and outbox describe the same setting.
    Stmt link(db_, "UPDATE audit_logs SET entity_id = ?2 WHERE id = ?1 AND entity_id IS NULL");
    link.bind(1, audit_id);
    link.bind(2, entity_id);
    link.step();

    tx.commit();
}

} // namespace pos::db
