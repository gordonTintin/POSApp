#pragma once

#include "DatabaseManager.h"

#include <sqlite3.h>

#include <cstdint>
#include <stdexcept>
#include <string>

namespace pos::db {

// Prepared-statement handle with typed binds and column readers.
class Stmt {
public:
    Stmt(DatabaseManager& db, const std::string& sql) : db_(db) {
        if (sqlite3_prepare_v2(db_.raw(), sql.c_str(), -1, &stmt_, nullptr) != SQLITE_OK) {
            throw std::runtime_error("Stmt: prepare failed: " + sql + " | " +
                                     sqlite3_errmsg(db_.raw()));
        }
    }

    ~Stmt() {
        if (stmt_) sqlite3_finalize(stmt_);
    }

    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    void reset() { sqlite3_reset(stmt_); sqlite3_clear_bindings(stmt_); }

    // Binding failures are rare but silent by default in SQLite (e.g.
    // SQLITE_TOOBIG for an oversized string), which would store the wrong
    // value. Surface them instead.
    void bind(int idx, std::int64_t v) { check_bind(sqlite3_bind_int64(stmt_, idx, v), idx); }
    void bind(int idx, int v)         { check_bind(sqlite3_bind_int(stmt_, idx, v), idx); }
    void bind(int idx, const std::string& v) {
        check_bind(sqlite3_bind_text(stmt_, idx, v.c_str(), -1, SQLITE_TRANSIENT), idx);
    }

    // true when a row is available (SQLITE_ROW); false on SQLITE_DONE; throws otherwise
    bool step() {
        int rc = sqlite3_step(stmt_);
        if (rc == SQLITE_ROW) return true;
        if (rc == SQLITE_DONE) return false;
        throw std::runtime_error(std::string("Stmt::step failed: ") + sqlite3_errmsg(db_.raw()));
    }

    std::int64_t col_i64(int col) const { return sqlite3_column_int64(stmt_, col); }
    std::string  col_text(int col) const {
        const unsigned char* p = sqlite3_column_text(stmt_, col);
        return p ? reinterpret_cast<const char*>(p) : std::string();
    }

private:
    void check_bind(int rc, int idx) const {
        if (rc != SQLITE_OK)
            throw std::runtime_error("Stmt::bind failed at index " + std::to_string(idx) +
                                     ": " + sqlite3_errmsg(db_.raw()));
    }

    DatabaseManager& db_;
    sqlite3_stmt* stmt_ = nullptr;
};

} // namespace pos::db
