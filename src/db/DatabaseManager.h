#pragma once

#include <sqlite3.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pos::db {

// Thin RAII-ish wrapper around a single SQLite connection.
// One connection per DatabaseManager; serialize access at the caller
// (transactions use BEGIN IMMEDIATE, so a single write lock is held).
class DatabaseManager {
public:
    explicit DatabaseManager(const std::string& db_path);
    ~DatabaseManager();

    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    sqlite3* raw() { return db_; }

    // Name of the database currently attached, used by tests.
    const std::string& path() const { return path_; }

    void exec(const std::string& sql);                 // throws on error
    void applyPragmas();                               // WAL + foreign_keys
    void applySchemaFile(const std::string& path);     // executes schema.sql

    // --- schema introspection (used by the migrator and its tests) ---------
    bool has_table(const std::string& name) const;
    bool has_column(const std::string& table, const std::string& column) const;
    std::vector<std::string> table_columns(const std::string& table) const;

    // Executes a query expected to return a single integer (-1 on error).
    std::int64_t scalar_int(const std::string& sql) const;

    // Executes a query expected to return one text value ("" when there is no
    // row). Used for PRAGMA integrity_check / user diagnostics.
    std::string scalar_text(const std::string& sql) const;

private:
    sqlite3*    db_ = nullptr;
    std::string path_;
};

} // namespace pos::db
