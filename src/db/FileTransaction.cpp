#include "FileTransaction.h"

#include <sqlite3.h>

#include <string>

namespace pos::db {

FileTransaction::FileTransaction(DatabaseManager& db) : db_(db) {
    char* err = nullptr;
    if (sqlite3_exec(db_.raw(), "BEGIN IMMEDIATE;", nullptr, nullptr, &err) != SQLITE_OK) {
        const std::string msg = err ? err : "unknown error";
        sqlite3_free(err);
        throw std::runtime_error("FileTransaction: BEGIN failed: " + msg);
    }
    // Repositories opened while this is active use SAVEPOINT pos_repo_tx
    // (see Transaction::Transaction), so they nest instead of ending it.
}

FileTransaction::~FileTransaction() {
    if (committed_) return;
    sqlite3_exec(db_.raw(), "ROLLBACK;", nullptr, nullptr, nullptr);
}

void FileTransaction::commit() {
    if (committed_) throw std::logic_error("FileTransaction: already committed");

    char* err = nullptr;
    if (sqlite3_exec(db_.raw(), "COMMIT;", nullptr, nullptr, &err) != SQLITE_OK) {
        const std::string msg = err ? err : "unknown error";
        sqlite3_free(err);
        sqlite3_exec(db_.raw(), "ROLLBACK;", nullptr, nullptr, nullptr);
        throw std::runtime_error("FileTransaction: COMMIT failed: " + msg);
    }
    committed_ = true;
}

} // namespace pos::db
