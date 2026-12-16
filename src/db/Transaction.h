#pragma once

#include "DatabaseManager.h"

#include <string>

namespace pos::db {

// RAII transaction guard.
//
//   BEGIN IMMEDIATE on construction (a write lock is taken up front, so two
//   writers can never interleave), COMMIT on commit(), automatic ROLLBACK on
//   scope exit if the caller forgot to commit or an exception unwound the
//   stack.
//
// The guard also tracks what happened, so callers and tests can assert on the
// outcome instead of guessing:
//
//   Status::Active      -> transaction still open
//   Status::Committed   -> commit() succeeded
//   Status::RolledBack  -> rollback() ran, or the transaction was closed by
//                          SQLite after a failed COMMIT
//
// A failed ROLLBACK cannot throw from the destructor; the failure is recorded
// and exposed through rollback_failed() / rollback_error().
class Transaction {
public:
    enum class Status { Active, Committed, RolledBack };

    explicit Transaction(DatabaseManager& db);
    ~Transaction();

    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    // Commits the transaction. Throws std::logic_error if the transaction is
    // no longer active and std::runtime_error if SQLite refuses the COMMIT
    // (in which case a best-effort ROLLBACK has already run).
    void commit();

    // Explicit, non-throwing rollback. Returns true when the transaction is
    // known to be closed. Safe to call more than once.
    bool rollback() noexcept;

    Status status() const noexcept { return status_; }
    bool active() const noexcept { return status_ == Status::Active; }
    bool committed() const noexcept { return status_ == Status::Committed; }

    bool rollback_failed() const noexcept { return rollback_failed_; }
    const std::string& rollback_error() const noexcept { return rollback_error_; }

private:
    DatabaseManager& db_;
    bool             nested_ = false;   // opened as SAVEPOINT inside a FileTransaction
    int              nested_depth_ = 0; // this guard's savepoint number (unique name)
    Status           status_ = Status::Active;
    bool             rollback_failed_ = false;
    std::string      rollback_error_;
};

// True while the connection has an open transaction (sqlite3_get_autocommit
// is 0). The shared audit/outbox writers use this to refuse work that would
// otherwise commit outside the caller's atomic unit.
bool in_transaction(DatabaseManager& db);

} // namespace pos::db
