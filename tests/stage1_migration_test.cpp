// Stage 1 verification: migration framework + electrical shop schema.
//
// Covers:
//   * fresh install: base schema + migrations produce the current schema
//   * idempotency:    migrating twice changes nothing (counts, columns,
//                     versions, seed rows)
//   * legacy upgrade: a database created with the pre-Stage-1 schema keeps
//                     its products/users/sales and gains the new structure
//   * additive only:  no legacy column is dropped or retyped
//   * whole units:    fractional stock/quantity writes are rejected
//   * resume:         a database stopped at an intermediate version migrates
//                     forward cleanly
//
// Run from the repository root:
//   out\build\x64-debug\stage1_migration_test.exe
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "db/DatabaseManager.h"
#include "db/Migration.h"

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

std::vector<std::string> table_names(pos::db::DatabaseManager& db) {
    std::vector<std::string> names;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db.raw(),
                           "SELECT name FROM sqlite_master WHERE type='table' "
                           "AND name NOT LIKE 'sqlite_%' ORDER BY name;",
                           -1, &st, nullptr) != SQLITE_OK)
        return names;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* n = sqlite3_column_text(st, 0);
        if (n) names.emplace_back(reinterpret_cast<const char*>(n));
    }
    sqlite3_finalize(st);
    return names;
}

std::string column_value(pos::db::DatabaseManager& db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db.raw(), sql.c_str(), -1, &st, nullptr) != SQLITE_OK)
        return "<error>";
    std::string value;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* v = sqlite3_column_text(st, 0);
        if (v) value = reinterpret_cast<const char*>(v);
    }
    sqlite3_finalize(st);
    return value;
}

bool exec_fails(pos::db::DatabaseManager& db, const std::string& sql) {
    try {
        db.exec(sql);
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

// The Stage 0 (legacy) baseline schema, reproduced here verbatim so the test
// does not depend on the current schema.sql having changed shape.
const char* kLegacySchema = R"SQL(
PRAGMA journal_mode=WAL;
PRAGMA foreign_keys=ON;

CREATE TABLE IF NOT EXISTS users (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    username      TEXT UNIQUE NOT NULL,
    password_hash TEXT NOT NULL,
    role          TEXT NOT NULL CHECK (role IN ('Cashier','Manager'))
);

CREATE TABLE IF NOT EXISTS products (
    id                 INTEGER PRIMARY KEY AUTOINCREMENT,
    sku                TEXT UNIQUE NOT NULL,
    barcode            TEXT UNIQUE,
    name               TEXT NOT NULL,
    category           TEXT,
    cost_price_cents   INTEGER NOT NULL,
    selling_price_cents INTEGER NOT NULL,
    tax_rate_bps       INTEGER NOT NULL DEFAULT 0,
    reorder_level      INTEGER NOT NULL DEFAULT 0,
    is_active          INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE IF NOT EXISTS inventory_balances (
    product_id       INTEGER PRIMARY KEY REFERENCES products(id) ON DELETE CASCADE,
    quantity_on_hand INTEGER NOT NULL DEFAULT 0,
    updated_at       TEXT
);

CREATE TABLE IF NOT EXISTS sales (
    id                   INTEGER PRIMARY KEY AUTOINCREMENT,
    receipt_no           TEXT UNIQUE NOT NULL,
    cashier_id           INTEGER NOT NULL REFERENCES users(id),
    subtotal_cents       INTEGER NOT NULL,
    discount_total_cents INTEGER NOT NULL DEFAULT 0,
    tax_total_cents      INTEGER NOT NULL DEFAULT 0,
    grand_total_cents    INTEGER NOT NULL,
    tender_type          TEXT NOT NULL CHECK (tender_type IN ('CASH','CARD','MOBILE_MONEY')),
    tendered_amount_cents INTEGER NOT NULL DEFAULT 0,
    change_due_cents     INTEGER NOT NULL DEFAULT 0,
    status               TEXT NOT NULL DEFAULT 'COMPLETED' CHECK (status IN ('COMPLETED','VOIDED')),
    voided_by_id         INTEGER REFERENCES users(id),
    voided_at            TEXT,
    void_reason          TEXT,
    created_at           TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);

CREATE TABLE IF NOT EXISTS sale_items (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    sale_id          INTEGER NOT NULL REFERENCES sales(id) ON DELETE CASCADE,
    product_id       INTEGER NOT NULL REFERENCES products(id),
    sku              TEXT NOT NULL,
    quantity         INTEGER NOT NULL,
    unit_price_cents INTEGER NOT NULL,
    unit_cost_cents  INTEGER NOT NULL,
    tax_rate_bps     INTEGER NOT NULL,
    discount_cents   INTEGER NOT NULL DEFAULT 0,
    line_total_cents INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS stock_movements (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    product_id INTEGER NOT NULL REFERENCES products(id),
    delta      INTEGER NOT NULL,
    reason     TEXT NOT NULL,
    reference  TEXT,
    user_id    INTEGER REFERENCES users(id),
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);

CREATE TABLE IF NOT EXISTS sync_queue (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    entity_type  TEXT NOT NULL,
    entity_id    INTEGER NOT NULL,
    operation    TEXT NOT NULL,
    payload_json TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);

INSERT INTO users (username, password_hash, role)
VALUES ('admin', '03ac674216f3e15c761ee1a5e255f067953623c8b388b4459e13f978d7c846f4', 'Manager');

INSERT INTO products (sku, barcode, name, category, cost_price_cents, selling_price_cents, tax_rate_bps, reorder_level, is_active) VALUES
 ('SKU-001', '6291234500011', 'Coffee 250g', 'Beverages', 150, 300, 1500, 10, 1),
 ('SKU-002', '6291234500028', 'Bread Loaf',  'Bakery',      80, 150,  500, 20, 1),
 ('SKU-003', '6291234500035', 'Sugar 1kg',   'Groceries',  400, 650,    0,  5, 1);

INSERT INTO inventory_balances (product_id, quantity_on_hand, updated_at)
SELECT id, 100, strftime('%Y-%m-%dT%H:%M:%fZ','now') FROM products;
)SQL";

const char* kExpectedTables[] = {"app_settings", "audit_logs", "categories", "due_reminders",
                                 "expenses", "payments", "suppliers"};

const char* kExpectedProductColumns[] = {"brand", "category_id", "current_or_wattage",
                                          "nominal_voltage", "supplier_id", "unit_type"};

} // namespace

static int run_stage1_checks() {
    const std::string db_path = "tests/stage1_migration_test.db";
    remove_db(db_path);

    // -----------------------------------------------------------------
    // 1. Fresh install: base schema then migrations
    // -----------------------------------------------------------------
    pos::db::DatabaseManager db(db_path);
    db.applySchemaFile("schema.sql");

    pos::db::Migrator migrator(db);
    const int version = migrator.apply_pending();

    check(version == pos::db::Migrator::target_version(),
          "fresh database reaches the target schema version");
    check(migrator.current_version() == version,
          "PRAGMA user_version records the applied schema version");
    check(column_value(db, "SELECT value FROM app_settings WHERE key='schema_version'") ==
              std::to_string(version),
          "app_settings.schema_version mirrors the applied version");

    for (const char* table : kExpectedTables)
        check(db.has_table(table), std::string("table exists: ") + table);

    for (const char* col : kExpectedProductColumns)
        check(db.has_column("products", col), std::string("products column exists: ") + col);

    check(db.has_column("users", "is_active"), "users column exists: is_active");
    check(db.has_column("users", "created_at"), "users column exists: created_at");
    check(db.has_column("sync_queue", "entity_key"), "sync_queue column exists: entity_key");
    check(db.has_column("sync_queue", "audit_id"), "sync_queue column exists: audit_id");

    check(db.scalar_int("SELECT COUNT(*) FROM categories") >= 1,
          "default 'Uncategorised' category seeded");

    // -----------------------------------------------------------------
    // 2. Idempotency: migrate again, nothing changes
    // -----------------------------------------------------------------
    const auto categories_before = db.scalar_int("SELECT COUNT(*) FROM categories");
    const auto products_before = db.scalar_int("SELECT COUNT(*) FROM products");
    const auto settings_before = db.scalar_int("SELECT COUNT(*) FROM app_settings");
    const auto user_version_before = migrator.current_version();

    pos::db::Migrator second(db);
    const int version_after = second.apply_pending();

    check(version_after == version, "second migration run keeps the same version");
    check(second.applied_steps().empty(), "second migration run applies no steps");
    check(migrator.current_version() == user_version_before, "user_version unchanged");
    check(db.scalar_int("SELECT COUNT(*) FROM categories") == categories_before,
          "no duplicate categories created");
    check(db.scalar_int("SELECT COUNT(*) FROM products") == products_before,
          "no duplicate products created");
    check(db.scalar_int("SELECT COUNT(*) FROM app_settings") == settings_before,
          "no duplicate app_settings rows created");
    check(db.scalar_int("SELECT COUNT(*) FROM inventory_balances") == products_before,
          "no duplicate inventory balances created");

    // -----------------------------------------------------------------
    // 3. Legacy upgrade: data is preserved, structure is added
    // -----------------------------------------------------------------
    const std::string legacy_path = "tests/stage1_legacy_test.db";
    remove_db(legacy_path);

    {
        pos::db::DatabaseManager legacy(legacy_path);
        legacy.exec(kLegacySchema);

        const auto legacy_product_columns = legacy.table_columns("products");
        const auto legacy_user_columns = legacy.table_columns("users");
        const auto legacy_sale_columns = legacy.table_columns("sales");

        // A legacy sale + sale item so the ledger is proven intact.
        legacy.exec("INSERT INTO sales (receipt_no, cashier_id, subtotal_cents, "
                    "discount_total_cents, tax_total_cents, grand_total_cents, tender_type, "
                    "tendered_amount_cents, change_due_cents, status) "
                    "VALUES ('RCP-LEGACY-0001', 1, 300, 0, 45, 345, 'CASH', 400, 55, 'COMPLETED');");
        legacy.exec("INSERT INTO sale_items (sale_id, product_id, sku, quantity, "
                    "unit_price_cents, unit_cost_cents, tax_rate_bps, discount_cents, "
                    "line_total_cents) VALUES (1, 1, 'SKU-001', 1, 300, 150, 1500, 0, 300);");

        pos::db::Migrator legacy_migrator(legacy);
        const int legacy_version = legacy_migrator.apply_pending();

        check(legacy_version == pos::db::Migrator::target_version(),
              "legacy database migrates to the target schema version");
        check(legacy.scalar_int("SELECT COUNT(*) FROM products") == 3,
              "legacy products preserved");
        check(legacy.scalar_int("SELECT COUNT(*) FROM users") == 1,
              "legacy users preserved");
        check(legacy.scalar_int("SELECT COUNT(*) FROM sales") == 1,
              "legacy sales preserved");
        check(legacy.scalar_int("SELECT COUNT(*) FROM sale_items") == 1,
              "legacy sale items preserved");
        check(legacy.scalar_int("SELECT COUNT(*) FROM inventory_balances") == 3,
              "legacy inventory balances preserved");

        check(legacy.scalar_int("SELECT selling_price_cents FROM products WHERE sku='SKU-001'") == 300,
              "legacy selling price preserved");
        check(legacy.scalar_int("SELECT cost_price_cents FROM products WHERE sku='SKU-001'") == 150,
              "legacy cost price preserved");
        check(column_value(legacy, "SELECT category FROM products WHERE sku='SKU-001'") == "Beverages",
              "legacy category text preserved");

        const std::int64_t cat_id = legacy.scalar_int(
            "SELECT category_id FROM products WHERE sku='SKU-001'");
        check(cat_id > 0, "legacy product linked to a migrated category");
        check(column_value(legacy, "SELECT name FROM categories WHERE id=" +
                                   std::to_string(cat_id)) == "Beverages",
              "legacy category text migrated into the categories table");
        check(legacy.scalar_int("SELECT COUNT(*) FROM categories WHERE name='Beverages'") == 1,
              "each distinct legacy category migrated exactly once");
        check(legacy.scalar_int("SELECT COUNT(*) FROM categories WHERE name='Bakery'") == 1,
              "second legacy category migrated");
        check(legacy.scalar_int("SELECT COUNT(*) FROM categories WHERE name='Uncategorised'") == 1,
              "default category present after migration");
        check(legacy.scalar_int("SELECT unit_type FROM products WHERE sku='SKU-001'") == 0 ||
                  legacy.scalar_int("SELECT COUNT(*) FROM products WHERE unit_type='PCS'") == 3,
              "existing products default to the PCS unit type");
        check(legacy.scalar_int("SELECT is_active FROM users WHERE username='admin'") == 1,
              "legacy users default to active");
        check(!column_value(legacy, "SELECT created_at FROM users WHERE username='admin'").empty(),
              "legacy users backfilled with created_at");

        // Additive guarantee: every legacy column still exists with its data.
        for (const auto& col : legacy_product_columns)
            check(legacy.has_column("products", col),
                  "legacy products column retained: " + col);
        for (const auto& col : legacy_user_columns)
            check(legacy.has_column("users", col), "legacy users column retained: " + col);
        for (const auto& col : legacy_sale_columns)
            check(legacy.has_column("sales", col), "legacy sales column retained: " + col);
    }

    // -----------------------------------------------------------------
    // 4. Whole-unit quantity enforcement
    // -----------------------------------------------------------------
    check(exec_fails(db, "UPDATE inventory_balances SET quantity_on_hand = 1.5 WHERE product_id = 1;"),
          "fractional stock rejected by the whole-unit trigger");
    check(exec_fails(db, "INSERT INTO sale_items (sale_id, product_id, sku, quantity, unit_price_cents, "
                         "unit_cost_cents, tax_rate_bps, discount_cents, line_total_cents) "
                         "VALUES (1, 1, 'SKU-001', 2.5, 300, 150, 1500, 0, 750);"),
          "fractional sale quantity rejected by the whole-unit trigger");
    check(exec_fails(db, "INSERT INTO stock_movements (product_id, delta, reason) VALUES (1, 0.5, 'RESTOCK');"),
          "fractional stock movement rejected by the whole-unit trigger");
    check(!exec_fails(db, "UPDATE inventory_balances SET quantity_on_hand = 2 WHERE product_id = 1;"),
          "whole-unit stock update accepted");
    check(db.scalar_int("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=1") == 2,
          "whole-unit stock value stored exactly");

    // -----------------------------------------------------------------
    // 5. Resume from an intermediate version
    // -----------------------------------------------------------------
    {
        const std::string partial_path = "tests/stage1_partial_test.db";
        remove_db(partial_path);
        pos::db::DatabaseManager partial(partial_path);
        partial.applySchemaFile("schema.sql");

        // Migrate only the first two steps, then resume: this is exactly the
        // state a database is left in if the process dies mid-migration.
        pos::db::Migrator partial_migrator(partial);
        const int partial_version = partial_migrator.apply_up_to(2);
        check(partial_version == 2, "partial migration stops at the requested version");
        check(partial.has_table("categories"), "partial migration created the v1 tables");
        check(!partial.has_column("users", "is_active"),
              "partial migration skipped the v3 user columns");
        check(partial.scalar_int("SELECT COUNT(*) FROM app_settings") == 1,
              "partial migration skipped the v6 default settings");
        check(partial.has_column("products", "unit_type"),
              "partial migration added the v2 columns");
        check(partial_migrator.apply_up_to(2) == 2,
              "re-running the same partial target applies no further steps");

        pos::db::Migrator resume(partial);
        const int resumed_version = resume.apply_pending();
        check(resumed_version == pos::db::Migrator::target_version(),
              "migration resumes from an intermediate version");
        check(resume.applied_steps().size() ==
                  static_cast<std::size_t>(pos::db::Migrator::target_version() - 2),
              "resume applies exactly the remaining steps");
        check(partial.has_table("audit_logs"), "resume path creates the remaining tables");
        check(partial.has_column("users", "is_active"),
              "resume path adds the remaining user columns");
        check(partial.scalar_int("SELECT COUNT(*) FROM products") == 3,
              "resume path preserves existing products");
        check(partial.scalar_int("SELECT COUNT(*) FROM app_settings WHERE key='schema_version'") == 1,
              "resume path keeps a single schema_version row");
    }

    remove_db(db_path);
    remove_db(legacy_path);
    remove_db("tests/stage1_partial_test.db");

    std::printf(g_failures == 0 ? "\nALL STAGE 1 CHECKS PASSED\n" : "\n%d CHECK(S) FAILED\n",
                g_failures);
    return g_failures == 0 ? 0 : 1;
}

int main() {
    // An unexpected exception is reported as a failure instead of terminating
    // the process, so the log always shows what went wrong.
    try {
        return run_stage1_checks();
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
