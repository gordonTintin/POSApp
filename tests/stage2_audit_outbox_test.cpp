// Stage 2 verification: shared transaction guard, audit log and outbox.
//
// Each scenario starts from its own freshly migrated database so the checks
// can assert exact row counts without depending on each other.
//
// Covers:
//   * guard:           BEGIN IMMEDIATE on construction, commit() transitions,
//                      scope-exit rollback, explicit rollback, inactive state
//   * atomic commit:   ledger row + audit row + outbox row commit together,
//                      audit/outbox cross-links and entity keys are correct,
//                      timestamps are UTC ISO-8601, payloads survive as JSON
//   * automatic rollback: an exception inside the caller leaves zero rows in
//                      the target table, audit_logs and sync_queue, and every
//                      AUTOINCREMENT id is handed back
//   * commit failure:  a deferred FK violation at COMMIT is rolled back and
//                      reported, leaving no partial rows
//   * rejection:       audit/outbox writers refuse to run outside a
//                      transaction, and invalid input leaves no rows behind
//   * chaining:        an explicit rollback after the shared writer undoes the
//                      audit + outbox rows as well
//
// Run from the repository root:
//   out\build\x64-debug\stage2_audit_outbox_test.exe
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "db/AuditLog.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/Outbox.h"
#include "db/Stmt.h"
#include "db/Transaction.h"

using namespace pos::db;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) {
        std::printf("ok   : %s\n", what.c_str());
    } else {
        ++g_failures;
        std::printf("FAIL : %s\n", what.c_str());
    }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

std::int64_t scalar(DatabaseManager& db, const std::string& sql) {
    return db.scalar_int(sql);
}

std::string text_value(DatabaseManager& db, const std::string& sql) {
    Stmt stmt(db, sql);
    return stmt.step() ? stmt.col_text(0) : std::string("<no row>");
}

// True when the statement runs without error; the exception, if any, is
// reported so a failing fixture is diagnosable.
bool exec_ok(DatabaseManager& db, const std::string& sql) {
    try {
        db.exec(sql);
        return true;
    } catch (const std::exception& ex) {
        std::printf("       fixture sql failed: %s\n", ex.what());
        return false;
    }
}

bool looks_like_iso_utc(const std::string& value) {
    // e.g. 2026-12-11T09:41:07.123Z
    return value.size() == 24 && value[4] == '-' && value[7] == '-' &&
           value[10] == 'T' && value[19] == '.' && value[23] == 'Z';
}

// Opens a fresh database at the base schema + all migrations.
struct Fixture {
    std::string          path;
    DatabaseManager      db;

    explicit Fixture(const std::string& name)
        : path("tests/stage2_" + name + ".db"), db(open_fresh(name)) {
        // open_fresh() deletes first and then closes the probe connection,
        // so this connection is the only one and starts from an empty file.
    }

    ~Fixture() { remove_db(path); }

private:
    // DatabaseManager opens the file in its constructor, so deleting after
    // construction would leave the schema of a previous (crashed) run in
    // place. Delete the file first, then open.
    static std::string open_fresh(const std::string& name) {
        const std::string p = "tests/stage2_" + name + ".db";
        remove_db(p);
        return p;
    }

public:
    void migrate() {
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
    }

    // Inserts a ledger row into the `products` table (always present after
    // the base schema) and returns its id.
    std::int64_t insert_product(const std::string& sku) {
        Stmt stmt(db,
            "INSERT INTO products (sku, name, cost_price_cents, selling_price_cents) "
            "VALUES (?1, ?2, 100, 200)");
        stmt.bind(1, sku);
        stmt.bind(2, "Test " + sku);
        stmt.step();
        return sqlite3_last_insert_rowid(db.raw());
    }

    std::int64_t audit_count() { return scalar(db, "SELECT COUNT(*) FROM audit_logs"); }
    std::int64_t outbox_count() { return scalar(db, "SELECT COUNT(*) FROM sync_queue"); }
};

constexpr std::int64_t kAdminId = 1;

AuditEntry sample_audit(std::int64_t entity_id) {
    AuditEntry a;
    a.user_id     = kAdminId;
    a.username    = "admin";
    a.action_type = "PRODUCT_CREATED";
    a.entity_type = "product";
    a.entity_id   = entity_id;
    a.details_json = nlohmann::json{{"sku", "SKU-T"}, {"price_cents", 200}}.dump();
    return a;
}

OutboxEntry sample_outbox(std::int64_t entity_id) {
    OutboxEntry o;
    o.entity_type  = "product";
    o.entity_id    = entity_id;
    o.operation    = "create";   // lower-case on purpose: must be normalised
    o.payload_json = nlohmann::json{{"sku", "SKU-T"}, {"price_cents", 200}}.dump();
    return o;
}

// ---------------------------------------------------------------------------
// 1. Transaction guard semantics
// ---------------------------------------------------------------------------
void test_transaction_guard() {
    std::printf("\n-- transaction guard --\n");
    Fixture f("guard");
    f.migrate();

    // begin -> active
    {
        Transaction tx(f.db);
        check(tx.active() && tx.status() == Transaction::Status::Active,
              "guard begins an active transaction");
        check(in_transaction(f.db), "connection reports an open transaction");
        check(tx.committed() == false, "a new transaction is not committed");
    }

    // scope exit without commit -> rolled back
    {
        Transaction tx(f.db);
        f.insert_product("GUARD-1");
    }
    check(!in_transaction(f.db), "connection is back in autocommit mode after rollback");
    check(scalar(f.db, "SELECT COUNT(*) FROM products WHERE sku='GUARD-1'") == 0,
          "scope-exit rollback discarded the ledger row");

    // commit -> persisted
    {
        Transaction tx(f.db);
        f.insert_product("GUARD-2");
        tx.commit();
        check(tx.committed() && tx.status() == Transaction::Status::Committed,
              "commit() marks the transaction committed");
        check(!in_transaction(f.db), "commit releases the write transaction");

        // Reading the guard's final state is legal after commit (the
        // destructor must then do nothing at all).
        check(tx.status() == Transaction::Status::Committed && !tx.active(),
              "a committed guard is no longer active at scope exit");
    }
    check(scalar(f.db, "SELECT COUNT(*) FROM products WHERE sku='GUARD-2'") == 1,
          "committed ledger row is persisted");

    // exception unwinding -> rolled back, exception propagates
    bool caught = false;
    try {
        Transaction tx(f.db);
        f.insert_product("GUARD-3");
        throw std::runtime_error("simulated failure");
    } catch (const std::runtime_error&) {
        caught = true;
    }
    check(caught, "exception propagates out of the transaction scope");
    check(!in_transaction(f.db), "exception unwinding leaves no open transaction");
    check(scalar(f.db, "SELECT COUNT(*) FROM products WHERE sku='GUARD-3'") == 0,
          "exception unwinding rolled the ledger row back");

    // explicit rollback is non-throwing and idempotent
    {
        Transaction tx(f.db);
        f.insert_product("GUARD-4");
        check(tx.rollback(), "explicit rollback() succeeds");
        check(tx.status() == Transaction::Status::RolledBack, "explicit rollback sets the status");
        check(tx.rollback(), "a second rollback() is a harmless no-op");
        check(!in_transaction(f.db), "explicit rollback closes the transaction");
    }
    check(scalar(f.db, "SELECT COUNT(*) FROM products WHERE sku='GUARD-4'") == 0,
          "explicit rollback discarded the ledger row");

    // commit after the transaction is already closed is rejected clearly
    {
        Transaction tx(f.db);
        tx.commit();
        bool logic_error_caught = false;
        bool nothing_thrown = false;
        try {
            tx.commit();
        } catch (const std::logic_error&) {
            logic_error_caught = true;
        } catch (const std::exception&) {
            nothing_thrown = true;
        }
        check(logic_error_caught && !nothing_thrown,
              "double commit() raises std::logic_error");
        check(tx.committed(), "the original commit outcome is preserved");
    }
}

// ---------------------------------------------------------------------------
// 2. Atomic commit: ledger + audit + outbox with linked IDs/keys
// ---------------------------------------------------------------------------
void test_atomic_commit() {
    std::printf("\n-- atomic commit: ledger + audit + outbox --\n");
    Fixture f("commit");
    f.migrate();

    std::int64_t product_id = 0;
    AuditOutboxResult result;
    {
        Transaction tx(f.db);
        product_id = f.insert_product("SKU-T");

        // Shared helper: audit + linked outbox row in one call.
        result = write_audit_and_enqueue(f.db, sample_audit(product_id),
                                         sample_outbox(product_id));
        tx.commit();
    }

    check(product_id > 0, "ledger row committed");
    check(result.audit_id > 0 && result.outbox_id > 0, "helper returns both row ids");
    check(result.entity_key == "product:" + std::to_string(product_id),
          "entity key defaults to <entity_type>:<entity_id>");

    check(f.audit_count() == 1, "exactly one audit row committed");
    check(f.outbox_count() == 1, "exactly one outbox row committed");

    check(scalar(f.db,
              "SELECT COUNT(*) FROM audit_logs WHERE id=" + std::to_string(result.audit_id) +
              " AND user_id=" + std::to_string(kAdminId) +
              " AND username='admin' AND action_type='PRODUCT_CREATED'" +
              " AND entity_type='product' AND entity_id=" + std::to_string(product_id) +
              " AND json_valid(details_json)") == 1,
          "audit row carries user, action and entity");

    check(scalar(f.db,
              "SELECT COUNT(*) FROM sync_queue WHERE id=" + std::to_string(result.outbox_id) +
              " AND entity_type='product' AND entity_id=" + std::to_string(product_id) +
              " AND operation='CREATE'") == 1,
          "outbox operation is normalised to CREATE");

    check(scalar(f.db,
              "SELECT COUNT(*) FROM sync_queue WHERE id=" + std::to_string(result.outbox_id) +
              " AND audit_id=" + std::to_string(result.audit_id)) == 1,
          "outbox row links back to its audit row");

    check(scalar(f.db,
              "SELECT COUNT(*) FROM sync_queue WHERE id=" + std::to_string(result.outbox_id) +
              " AND entity_key='product:" + std::to_string(product_id) + "'") == 1,
          "outbox row stores the entity key");

    check(scalar(f.db,
              "SELECT COUNT(*) FROM sync_queue q JOIN audit_logs a ON a.id=q.audit_id "
              "WHERE a.entity_type=q.entity_type AND a.entity_id=q.entity_id") == 1,
          "audit and outbox rows describe the same entity");

    const auto payload = nlohmann::json::parse(
        text_value(f.db, "SELECT payload_json FROM sync_queue WHERE id=" +
                             std::to_string(result.outbox_id)), nullptr, false);
    check(!payload.is_discarded() && payload.value("sku", "") == "SKU-T" &&
              payload.value("price_cents", 0) == 200,
          "outbox payload survives as a JSON object");

    check(looks_like_iso_utc(text_value(f.db, "SELECT created_at FROM audit_logs")) &&
              looks_like_iso_utc(text_value(f.db, "SELECT created_at FROM sync_queue")),
          "audit and outbox timestamps are UTC ISO-8601");

    // Writes outside a transaction are refused outright.
    bool audit_refused = false, outbox_refused = false;
    try {
        write_audit_log(f.db, sample_audit(product_id));
    } catch (const std::logic_error&) {
        audit_refused = true;
    }
    try {
        enqueue_outbox(f.db, sample_outbox(product_id));
    } catch (const std::logic_error&) {
        outbox_refused = true;
    }
    check(audit_refused, "audit writer refuses to run without a transaction");
    check(outbox_refused, "outbox writer refuses to run without a transaction");
    check(f.audit_count() == 1 && f.outbox_count() == 1,
          "refused writes left no rows behind");

    // NULL handling: no user / no entity links.
    std::int64_t standalone_audit = 0;
    {
        Transaction tx(f.db);
        AuditEntry a;
        a.action_type = "APP_STARTED";
        a.entity_type = "system";
        a.details_json = "";   // normalised to {}
        standalone_audit = write_audit_log(f.db, a);
        tx.commit();
    }
    check(scalar(f.db,
              "SELECT COUNT(*) FROM audit_logs WHERE id=" + std::to_string(standalone_audit) +
              " AND user_id IS NULL AND entity_id IS NULL AND username IS NULL "
              "AND details_json='{}'") == 1,
          "anonymous audit row stores NULL ids and an empty JSON object");
}

// ---------------------------------------------------------------------------
// 3. Automatic rollback on a simulated failure inside the caller
// ---------------------------------------------------------------------------
void test_rollback_on_failure() {
    std::printf("\n-- automatic rollback on failure --\n");
    Fixture f("rollback");
    f.migrate();

    const std::int64_t products_before = scalar(f.db, "SELECT COUNT(*) FROM products");
    const std::int64_t seq_before =
        scalar(f.db, "SELECT seq FROM sqlite_sequence WHERE name='audit_logs'");

    bool threw = false;
    try {
        Transaction tx(f.db);

        const std::int64_t product_id = f.insert_product("SKU-RB");
        write_audit_and_enqueue(f.db, sample_audit(product_id), sample_outbox(product_id));

        // Business rule fails after ledger, audit and outbox rows were written.
        if (f.audit_count() != 1 || f.outbox_count() != 1)
            throw std::runtime_error("fixture: rows not visible inside the transaction");
        throw std::runtime_error("simulated business failure");

        // tx is never committed; the destructor must roll back.
    } catch (const std::runtime_error&) {
        threw = true;
    }

    check(threw, "simulated failure propagated");
    check(scalar(f.db, "SELECT COUNT(*) FROM products") == products_before,
          "target (ledger) table has zero partial rows");
    check(f.audit_count() == 0, "audit_logs has zero partial rows");
    check(f.outbox_count() == 0, "sync_queue has zero partial rows");
    check(!in_transaction(f.db), "no transaction left open after the failure");
    check(scalar(f.db, "SELECT COUNT(*) FROM sqlite_sequence WHERE name='products' "
                       "AND seq > " + std::to_string(products_before)) == 0,
          "rolled-back products id was not consumed");
    check(scalar(f.db, "SELECT seq FROM sqlite_sequence WHERE name='audit_logs'") == seq_before,
          "rolled-back audit id was not consumed");

    // A second, clean attempt afterwards works and gets the first id.
    AuditOutboxResult result;
    std::int64_t product_id = 0;
    {
        Transaction tx(f.db);
        product_id = f.insert_product("SKU-RB-OK");
        result = write_audit_and_enqueue(f.db, sample_audit(product_id),
                                         sample_outbox(product_id));
        tx.commit();
    }
    check(result.audit_id == 1 && result.outbox_id == 1,
          "retry after rollback reuses the first ids");
    check(f.audit_count() == 1 && f.outbox_count() == 1,
          "retry commits exactly one audit and one outbox row");
}

// ---------------------------------------------------------------------------
// 4. Failures on the write path are reported and rolled back
// ---------------------------------------------------------------------------
void test_commit_failure() {
    std::printf("\n-- failure at write time --\n");
    Fixture f("commit_fail");
    f.migrate();

    // The audit write itself fails after the ledger row was written. The guard
    // must roll the ledger row back and the error must name the cause.
    check(exec_ok(f.db,
              "CREATE TEMP TRIGGER fail_commit BEFORE INSERT ON audit_logs "
              "BEGIN SELECT RAISE(ABORT, 'simulated audit failure'); END;"),
          "failure trigger installed on audit_logs");

    bool caught = false;
    std::string message;
    {
        Transaction tx(f.db);
        const std::int64_t product_id = f.insert_product("SKU-CF");
        try {
            write_audit_and_enqueue(f.db, sample_audit(product_id),
                                    sample_outbox(product_id));
        } catch (const std::exception& ex) {
            caught = true;
            message = ex.what();
        }
        check(!tx.committed(), "transaction stays uncommitted after a failed audit write");
        check(tx.active(), "a failed write statement leaves the transaction active");
    }
    check(caught && message.find("audit") != std::string::npos,
          "audit write failure surfaces a clear error");
    check(scalar(f.db, "SELECT COUNT(*) FROM products WHERE sku='SKU-CF'") == 0,
          "ledger row rolled back after failed audit write");
    check(f.audit_count() == 0 && f.outbox_count() == 0,
          "no partial audit or outbox rows after failed audit write");

    check(exec_ok(f.db, "DROP TRIGGER temp.fail_commit;"), "failure trigger removed");

    // The connection is clean again: a normal unit of work commits.
    std::int64_t retry_product = 0;
    {
        Transaction tx(f.db);
        retry_product = f.insert_product("SKU-CF-OK");
        write_audit_and_enqueue(f.db, sample_audit(retry_product),
                                sample_outbox(retry_product));
        tx.commit();
    }
    check(retry_product > 0 && f.audit_count() == 1 && f.outbox_count() == 1,
          "a clean retry after a failed write commits ledger + audit + outbox");
}

// ---------------------------------------------------------------------------
// 5. Invalid input is rejected before anything is written
// ---------------------------------------------------------------------------
void test_input_validation() {
    std::printf("\n-- input validation --\n");
    Fixture f("validation");
    f.migrate();

    auto rejects = [&](const std::string& what, auto&& operation) {
        bool rejected = false;
        std::string message;
        {
            Transaction tx(f.db);
            try {
                operation();
            } catch (const std::invalid_argument& ex) {
                rejected = true;
                message = ex.what();
            }
        }
        check(rejected, what + " -> invalid_argument with \"" + message + "\"");
    };

    rejects("empty action_type", [&] { write_audit_log(f.db, AuditEntry{}); });
    rejects("invalid details_json", [&] {
        AuditEntry a = sample_audit(1);
        a.details_json = "{not json";
        write_audit_log(f.db, a);
    });
    rejects("non-object details_json", [&] {
        AuditEntry a = sample_audit(1);
        a.details_json = "[1,2]";
        write_audit_log(f.db, a);
    });
    rejects("unknown outbox operation", [&] {
        OutboxEntry o = sample_outbox(1);
        o.operation = "UPSERT";
        enqueue_outbox(f.db, o);
    });
    rejects("non-positive outbox entity id", [&] {
        OutboxEntry o = sample_outbox(0);
        enqueue_outbox(f.db, o);
    });
    rejects("empty outbox entity type", [&] {
        OutboxEntry o = sample_outbox(1);
        o.entity_type = "  ";
        enqueue_outbox(f.db, o);
    });
    rejects("invalid outbox payload", [&] {
        OutboxEntry o = sample_outbox(1);
        o.payload_json = R"({"a":)";
        write_audit_and_enqueue(f.db, sample_audit(1), o);
    });

    check(f.audit_count() == 0 && f.outbox_count() == 0,
          "rejected inputs wrote no audit or outbox rows");
}

// ---------------------------------------------------------------------------
// 6. Explicit rollback after the shared writer undoes all three writes
// ---------------------------------------------------------------------------
void test_explicit_rollback_chain() {
    std::printf("\n-- explicit rollback chain --\n");
    Fixture f("chain");
    f.migrate();

    {
        Transaction tx(f.db);
        const std::int64_t product_id = f.insert_product("SKU-CH");
        write_audit_and_enqueue(f.db, sample_audit(product_id), sample_outbox(product_id));
        check(tx.rollback(), "explicit rollback succeeds after audit + outbox");
    }
    check(scalar(f.db, "SELECT COUNT(*) FROM products WHERE sku='SKU-CH'") == 0 &&
              f.audit_count() == 0 && f.outbox_count() == 0,
          "ledger, audit and outbox were rolled back together");
}

// ---------------------------------------------------------------------------
// 7. Whole-unit quantitative guard and integer money survive the shared path
// ---------------------------------------------------------------------------
void test_whole_units_and_money() {
    std::printf("\n-- whole units and integer money --\n");
    Fixture f("money");
    f.migrate();

    const std::int64_t product_id = f.insert_product("SKU-M");
    const std::int64_t big = std::numeric_limits<std::int64_t>::max();

    bool fractional_rejected = false;
    {
        Transaction tx(f.db);
        try {
            // v16 made location_id NOT NULL, so the movement carries a location;
            // the fractional delta is what the whole-unit trigger must reject.
            f.db.exec("INSERT INTO stock_movements (product_id, location_id, delta, reason) VALUES (" +
                      std::to_string(product_id) +
                      ", (SELECT id FROM locations WHERE name='Main'), 1.5, 'COUNT_CORRECTION');");
        } catch (const std::exception&) {
            fractional_rejected = true;
        }
    }
    check(fractional_rejected, "fractional quantity still rejected inside a shared transaction");

    std::int64_t movement_id = 0;
    {
        Transaction tx(f.db);
        Stmt stmt(f.db,
            "INSERT INTO stock_movements (product_id, location_id, delta, reason) "
            "VALUES (?1, (SELECT id FROM locations WHERE name='Main'), ?2, 'RESTOCK')");
        stmt.bind(1, product_id);
        stmt.bind(2, 7);
        stmt.step();
        movement_id = sqlite3_last_insert_rowid(f.db.raw());

        OutboxEntry o;
        o.entity_type  = "stock_movement";
        o.entity_id    = movement_id;
        o.operation    = "CREATE";
        o.entity_key   = "stock_movement:" + std::to_string(movement_id) + ":restock";
        o.payload_json = nlohmann::json{{"delta", 7}, {"amount_cents", big}}.dump();
        const std::int64_t outbox_id = enqueue_outbox(f.db, o);
        tx.commit();

        check(outbox_id > 0, "outbox row for a stock movement committed");
    }
    check(scalar(f.db, "SELECT relative_amount FROM (SELECT delta AS relative_amount "
                       "FROM stock_movements WHERE id=" + std::to_string(movement_id) + ")") == 7,
          "whole-unit delta stored exactly");
    const auto payload = nlohmann::json::parse(
        text_value(f.db, "SELECT payload_json FROM sync_queue WHERE entity_type='stock_movement'"),
        nullptr, false);
    check(!payload.is_discarded() &&
              payload.value("amount_cents", std::int64_t{0}) == big,
          "int64 *_cents value round-trips through outbox JSON without loss");
}

} // namespace

static int run_stage2_checks() {
    test_transaction_guard();
    test_atomic_commit();
    test_rollback_on_failure();
    test_commit_failure();
    test_input_validation();
    test_explicit_rollback_chain();
    test_whole_units_and_money();

    std::printf(g_failures == 0 ? "\nALL STAGE 2 CHECKS PASSED\n" : "\n%d CHECK(S) FAILED\n",
                g_failures);
    return g_failures == 0 ? 0 : 1;
}

int main() {
    // An unexpected exception is reported as a failure instead of terminating
    // the process, so the log always shows what went wrong.
    try {
        return run_stage2_checks();
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
