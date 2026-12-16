// Stage 11 verification: the CSV reader used by the Bulk Import page.
//
// Run from the repository root:
//   out\build\x64-debug\stage9_bulk_import_test.exe
#include <cstdio>
#include <string>

#include "core/CsvParser.h"
#include "core/PinHash.h"
#include "db/DatabaseManager.h"
#include "db/FileTransaction.h"
#include "db/Migration.h"
#include "db/Transaction.h"
#include "db/UserRepository.h"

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

std::int64_t count_users(pos::db::DatabaseManager& db) {
    return db.scalar_int("SELECT COUNT(*) FROM users");
}

// The importer runs repository calls inside one FileTransaction; each repo
// Transaction becomes a savepoint, so one failed row rolls the whole file back.
void test_file_transaction() {
    std::printf("\n-- file-level transaction --\n");
    const std::string db_path = "tests/stage9_import.db";
    remove_db(db_path);
    pos::db::DatabaseManager db(db_path);
    db.applySchemaFile("schema.sql");
    pos::db::Migrator(db).apply_pending();   // users.is_active and the shop tables

    pos::db::UserRepository users(db);
    const std::int64_t admin_id = db.scalar_int("SELECT id FROM users WHERE username='admin'");
    const std::int64_t before = count_users(db);

    // Two commits then a failure: nothing may persist.
    bool threw = false;
    try {
        pos::db::FileTransaction file_tx(db);
        users.create_user(admin_id, "roll_a", "1234", "Cashier");
        users.create_user(admin_id, "roll_b", "1234", "Cashier");
        users.create_user(admin_id, "roll_a", "1234", "Cashier");   // duplicate -> fails
        file_tx.commit();
    } catch (const std::exception&) {
        threw = true;
    }
    check(threw, "a failing inner write aborts the file transaction");
    check(count_users(db) == before, "both earlier users rolled back with the file");
    check(!pos::db::in_transaction(db), "no outer transaction left open");

    // A clean file commits every row.
    {
        pos::db::FileTransaction file_tx(db);
        users.create_user(admin_id, "keep_a", "1234", "Cashier");
        users.create_user(admin_id, "keep_b", "1234", "Manager");
        file_tx.commit();
    }
    check(count_users(db) == before + 2, "a clean file commits all of its rows");
    check(!pos::db::in_transaction(db), "commit ends the file transaction");

    // The repository Transaction guard is unchanged outside a file transaction.
    {
        pos::db::Transaction tx(db);
        users.create_user(admin_id, "solo", "1234", "Cashier");
        tx.rollback();
    }
    check(count_users(db) == before + 2, "a plain Transaction still rolls back on its own");

    remove_db(db_path);
}

} // namespace

int main() {
    using pos::core::parse_csv;

    std::printf("\n-- CSV reader --\n");

    // Plain records, LF and CRLF.
    {
        const auto doc = parse_csv("sku,name,price\nA1,Lamp,300\nA2,Wire,\"1,200\"\n");
        check(doc.error.empty(), "plain file parses without error");
        check(doc.header.size() == 3 && doc.header[0] == "sku" && doc.header[2] == "price",
              "header is read");
        check(doc.rows.size() == 2, "two data records are read");
        check(doc.rows[1].fields.size() == 3 && doc.rows[1].fields[2] == "1,200",
              "a quoted comma stays inside its field");
        check(doc.rows[0].line == 2 && doc.rows[1].line == 3,
              "record line numbers point at the physical line");
    }
    {
        const auto doc = parse_csv("a,b\r\n1,2\r\n3,4\r\n");
        check(doc.error.empty() && doc.rows.size() == 2 && doc.rows[1].fields[1] == "4",
              "CRLF records parse");
    }

    // Escaped quotes and embedded newlines.
    {
        const auto doc = parse_csv("name,notes\n\"13\"\" socket\",\"first\nsecond\"\n");
        check(doc.rows.size() == 1 && doc.rows[0].fields[0] == "13\" socket",
              "doubled quotes collapse to one quote");
        check(doc.rows[0].fields[1] == "first\nsecond",
              "a quoted newline stays inside the field");
        check(doc.rows[0].line == 2, "the record starts on line 2");
    }

    // BOM, trailing/leading empty fields, blank lines.
    {
        const auto doc = parse_csv("\xEF\xBB\xBFsku,name\n,A,\n\nB,\n");
        check(doc.header[0] == "sku", "a UTF-8 BOM is stripped from the header");
        check(doc.rows.size() == 2, "blank physical lines are skipped");
        // ",A," is a record whose first field is empty (the trailing comma is a
        // third, empty field); a bare newline is a blank *line* and is skipped.
        // Exactly the two real records survive.
        check(doc.rows[0].fields.size() == 3 && doc.rows[0].fields[0].empty() &&
                  doc.rows[0].fields[1] == "A" && doc.rows[0].fields[2].empty(),
              "an empty first field is preserved");
        check(doc.rows[1].fields.size() == 2 && doc.rows[1].fields[1].empty(),
              "a trailing empty field is preserved");
    }

    // Errors.
    {
        const auto doc = parse_csv("sku,name\nA1,\"unterminated\n");
        check(!doc.error.empty(), "an unterminated quote is an error");
        check(doc.error.find("line 2") != std::string::npos,
              "the error names the offending line");
    }

    // Header only.
    {
        const auto doc = parse_csv("sku,name\n");
        check(doc.error.empty() && doc.header.size() == 2 && doc.rows.empty(),
              "a header-only file yields no rows");
    }

    // Numbers keep their raw text so the importer can validate them.
    {
        const auto doc = parse_csv("amount\n00150\n-20\n");
        check(doc.rows[0].fields[0] == "00150" && doc.rows[1].fields[0] == "-20",
              "numeric fields are returned verbatim");
    }

    test_file_transaction();

    std::printf(g_failures == 0 ? "\nALL STAGE 11 CHECKS PASSED\n"
                                : "\n%d CHECK(S) FAILED\n",
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
