#include "Transaction.h"

#include <stdexcept>
#include <string>

namespace pos::db {
namespace {
// Savepoint names are per-connection, so two nested guards must not share one:
// RELEASE of the inner name would pop the outer savepoint instead of nesting.
// Each nested guard therefore takes the next depth number as its own name.
int g_savepoint_depth = 0;
} // namespace

Transaction::Transaction(DatabaseManager& db) : db_(db) {
    // Inside an enclosing transaction (a bulk-import FileTransaction, or a
    // repository called from another repository) SQLite already holds the write
    // lock and BEGIN would fail; use a savepoint so the repository's atomic unit
    // nests inside it instead of replacing it.
    nested_ = in_transaction(db_);
    if (nested_) nested_depth_ = ++g_savepoint_depth;
    try {
        if (nested_) {
            db_.exec("SAVEPOINT pos_repo_tx_" + std::to_string(nested_depth_) + ";");
        } else {
            db_.exec("BEGIN IMMEDIATE;");
        }
    } catch (...) {
        // No transaction to roll back if BEGIN itself failed.
        if (nested_) --g_savepoint_depth;
        status_ = Status::RolledBack;
        throw;
    }
}

Transaction::~Transaction() {
    if (status_ == Status::Active) {
        rollback();
    }
}

void Transaction::commit() {
    if (status_ != Status::Active) {
        throw std::logic_error(
            "Transaction::commit: transaction is not active "
            "(already committed or rolled back)");
    }

    try {
        if (nested_) {
            db_.exec("RELEASE pos_repo_tx_" + std::to_string(nested_depth_) + ";");
            --g_savepoint_depth;
        } else {
            db_.exec("COMMIT;");
        }
    } catch (const std::exception& ex) {
        // A failed COMMIT leaves the transaction open (SQLITE_BUSY) or has
        // already been rolled back by SQLite. Close it either way so the
        // connection never leaks a write lock, then surface the original
        // failure.
        rollback();
        throw std::runtime_error(std::string("Transaction::commit failed: ") + ex.what());
    }

    status_ = Status::Committed;
}

bool Transaction::rollback() noexcept {
    if (status_ != Status::Active) return true;

    try {
        if (nested_) {
            // Discards this guard's changes and un-nests from the enclosing
            // transaction instead of ending it.
            db_.exec("ROLLBACK TO pos_repo_tx_" + std::to_string(nested_depth_) + ";");
            db_.exec("RELEASE pos_repo_tx_" + std::to_string(nested_depth_) + ";");
            --g_savepoint_depth;
        } else {
            db_.exec("ROLLBACK;");
        }
        status_ = Status::RolledBack;
        return true;
    } catch (const std::exception& ex) {
        rollback_failed_ = true;
        rollback_error_ = ex.what();

        // SQLite may have already closed the transaction on its own; only
        // keep the Active state when a transaction is genuinely still open.
        if (nested_ && nested_depth_ == g_savepoint_depth) --g_savepoint_depth;
        if (!in_transaction(db_)) {
            status_ = Status::RolledBack;
            g_savepoint_depth = 0;
        }
        return false;
    }
}

bool in_transaction(DatabaseManager& db) {
    return sqlite3_get_autocommit(db.raw()) == 0;
}

} // namespace pos::db
