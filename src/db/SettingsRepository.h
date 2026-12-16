#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct Setting {
    std::string key;
    std::string value;
};

// Typed settings the application understands. Values are always stored as
// TEXT in app_settings and validated here so a bad value never reaches the DB.
class SettingsRepository {
public:
    explicit SettingsRepository(DatabaseManager& db) : db_(db) {}

    // Reads (any user).
    std::vector<Setting> all();
    std::optional<std::string> get(const std::string& key);

    // Typed getters with defaults and overflow-safe parsing.
    std::int64_t get_int(const std::string& key, std::int64_t fallback);
    std::string  get_text(const std::string& key, const std::string& fallback = {});

    // Manager-only, audited, syncable writes. Updates or inserts the row.
    void set(std::int64_t actor_id, const std::string& key, const std::string& value);
    void set_int(std::int64_t actor_id, const std::string& key, std::int64_t value);

    // Keys restored from migrations defaults; used by the settings page.
    static std::vector<std::string> known_keys();

private:
    void write(std::int64_t actor_id, const std::string& key, const std::string& value);
    DatabaseManager& db_;
};

} // namespace pos::db
