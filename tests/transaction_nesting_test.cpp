// Nested transaction verification.
//
// The repository Transaction guard opens a SAVEPOINT when it is created inside
// an enclosing transaction (a bulk-import FileTransaction, or another
// repository's transaction). Each level must have its own savepoint name, so an
// inner commit must not release the outer level and an inner rollback must not
// discard the outer level's work.
//
// Run from the repository root:
//   out\build\x64-debug\transaction_nesting_test.exe
#include <cstdio>
#include <string>

#include "core/Sha256.h"
#include "db/DatabaseManager.h"
#include "db/FileTransaction.h"
#include "db/Migration.h"
#include "db/Stmt.h"
#include "db/Transaction.h"
#include "db/UserRepository.h"

using namespace pos::db;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

std::int64_t user_count(DatabaseManager& db, const std::string& username) {
    Stmt q(db, "SELECT COUNT(*) FROM users WHERE username = ?1");
    q.bind(1, username);
    return q.step() ? q.col_i64(0) : -1;
}

} // namespace

int main() {
    try {
        std::printf("\n-- nested transactions --\n");
        const std::string db_path = "tests/transaction_nesting.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();   // users.is_active and the v9 tables

        UserRepository users(db);
        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");

        // --- Three levels: FileTransaction > Transaction > Transaction ---------
        {
            FileTransaction file_tx(db);
            users.create_user(admin, "level1", "1234", "Cashier");

            {
                Transaction outer(db);                       // savepoint depth 1
                users.create_user(admin, "level2", "1234", "Cashier");

                {
                    Transaction inner(db);                   // savepoint depth 2
                    users.create_user(admin, "level3", "1234", "Cashier");
                    inner.commit();                          // must not end `outer`
                    check(user_count(db, "level3") == 1, "inner commit wrote level3");
                }

                check(in_transaction(db),
                      "the enclosing transaction is still open after an inner commit");
                check(user_count(db, "level2") == 1, "outer work is still visible inside outer");
                outer.commit();
            }

            check(in_transaction(db),
                  "the FileTransaction is still open after nested commits");
            users.create_user(admin, "level4", "1234", "Cashier");
            file_tx.commit();
        }
        check(user_count(db, "level1") == 1 && user_count(db, "level2") == 1 &&
                  user_count(db, "level3") == 1 && user_count(db, "level4") == 1,
              "all four levels committed");

        // --- Inner rollback must not discard the outer level's work ----------
        {
            FileTransaction file_tx(db);
            Transaction outer(db);
            users.create_user(admin, "keep_outer", "1234", "Cashier");
            {
                Transaction inner(db);
                users.create_user(admin, "drop_inner", "1234", "Cashier");
                inner.rollback();
            }
            check(user_count(db, "drop_inner") == 0, "inner rollback discarded level3 work");
            check(user_count(db, "keep_outer") == 1, "outer work survived the inner rollback");
            outer.commit();
            file_tx.commit();
        }
        check(user_count(db, "keep_outer") == 1 && user_count(db, "drop_inner") == 0,
              "outer committed after an independent inner rollback");

        // --- Outer rollback must discard a committed inner level -------------
        {
            FileTransaction file_tx(db);
            Transaction outer(db);
            users.create_user(admin, "survives", "1234", "Cashier");
            {
                Transaction inner(db);
                users.create_user(admin, "committed_inner", "1234", "Cashier");
                inner.commit();
            }
            outer.rollback();
            check(user_count(db, "committed_inner") == 0,
                  "outer rollback discarded the committed inner savepoint");
            users.create_user(admin, "after_inner", "1234", "Cashier");
            file_tx.commit();
        }
        check(user_count(db, "committed_inner") == 0 && user_count(db, "after_inner") == 1,
              "the file transaction still commits its own work afterwards");

        // --- A plain (non-nested) Transaction is unchanged -------------------
        {
            Transaction tx(db);
            users.create_user(admin, "plain", "1234", "Cashier");
            tx.rollback();
        }
        check(user_count(db, "plain") == 0, "a plain Transaction still rolls back on its own");

        remove_db(db_path);

        std::printf(g_failures == 0 ? "\nALL NESTING CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
