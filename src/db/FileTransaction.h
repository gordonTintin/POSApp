#pragma once

#include "DatabaseManager.h"

#include <stdexcept>

namespace pos::db {

// Whole-file atomicity for the Bulk Import page.
//
// The repositories each open their own BEGIN IMMEDIATE transaction, and SQLite
// does not nest those. FileTransaction opens one outer transaction and installs
// a commit/rollback hook pair so every repo's inner "COMMIT"/"ROLLBACK" only
// closes its own savepoint-level scope. If any row fails, everything the
// import wrote is rolled back together.
//
// Scope note: the depth counter is process-global; the app is single-connection
// on the UI thread, which is the only place imports run.
class FileTransaction {
public:
    explicit FileTransaction(DatabaseManager& db);
    ~FileTransaction();

    FileTransaction(const FileTransaction&) = delete;
    FileTransaction& operator=(const FileTransaction&) = delete;

    // Commits the whole file. Throws (after ROLLBACK) on failure.
    void commit();

private:
    DatabaseManager& db_;
    bool             committed_ = false;
};

} // namespace pos::db
