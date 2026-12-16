#include "DatabaseManager.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace pos::db {

DatabaseManager::DatabaseManager(const std::string& db_path) : path_(db_path) {
    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        std::string msg = db_ ? sqlite3_errmsg(db_) : "out of memory";
        if (db_) sqlite3_close(db_);
        db_ = nullptr;
        throw std::runtime_error("DatabaseManager: cannot open " + db_path + ": " + msg);
    }
    // Must run first: without a busy timeout a writer that finds the database
    // locked fails immediately instead of waiting for the lock to clear.
    exec("PRAGMA busy_timeout=5000;");
    applyPragmas();
}

DatabaseManager::~DatabaseManager() {
    if (db_) sqlite3_close(db_);
}

void DatabaseManager::exec(const std::string& sql) {
    char* err = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "unknown error";
        sqlite3_free(err);
        // Keep the diagnostic bounded: a whole schema (or a long statement)
        // would otherwise be copied into the exception message.
        constexpr std::size_t kMaxSqlInMessage = 512;
        std::string sql_fragment = sql.substr(0, kMaxSqlInMessage);
        if (sql.size() > kMaxSqlInMessage) sql_fragment += " ... (truncated)";
        throw std::runtime_error("DatabaseManager::exec failed: " + msg + " | sql: " + sql_fragment);
    }
}

void DatabaseManager::applyPragmas() {
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA foreign_keys=ON;");
    exec("PRAGMA busy_timeout=5000;");
}

void DatabaseManager::applySchemaFile(const std::string& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("DatabaseManager: schema file not found: " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    exec(ss.str());
}

// ---------------------------------------------------------------------------
// Schema introspection
// ---------------------------------------------------------------------------
namespace {

// SQLite identifiers cannot be bound as parameters; quote them safely.
std::string quote_identifier(const std::string& name) {
    std::string out = "\"";
    for (char c : name) {
        if (c == '"') out += "\"\"";
        else out += c;
    }
    out += "\"";
    return out;
}

} // namespace

bool DatabaseManager::has_table(const std::string& name) const {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?;",
                           -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    const bool found = sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return found;
}

std::vector<std::string> DatabaseManager::table_columns(const std::string& table) const {
    std::vector<std::string> columns;
    sqlite3_stmt* st = nullptr;
    const std::string sql = "PRAGMA table_info(" + quote_identifier(table) + ");";
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK)
        return columns;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* name = sqlite3_column_text(st, 1);
        if (name) columns.emplace_back(reinterpret_cast<const char*>(name));
    }
    sqlite3_finalize(st);
    return columns;
}

bool DatabaseManager::has_column(const std::string& table, const std::string& column) const {
    const auto columns = table_columns(table);
    return std::find(columns.begin(), columns.end(), column) != columns.end();
}

std::string DatabaseManager::scalar_text(const std::string& sql) const {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK)
        return std::string();
    std::string value;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* p = sqlite3_column_text(st, 0);
        if (p) value = reinterpret_cast<const char*>(p);
    }
    sqlite3_finalize(st);
    return value;
}

std::int64_t DatabaseManager::scalar_int(const std::string& sql) const {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK)
        return -1;
    std::int64_t value = -1;
    if (sqlite3_step(st) == SQLITE_ROW) value = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return value;
}

} // namespace pos::db
