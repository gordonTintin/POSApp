#include "Migration.h"

#include "Stmt.h"
#include "Transaction.h"
#include "core/PinHash.h"

#include <algorithm>
#include <stdexcept>

namespace pos::db {
namespace {

// ---------------------------------------------------------------------------
// v1 — core electrical-shop tables
// ---------------------------------------------------------------------------
const std::vector<const char*> kV1Statements = {
    "CREATE TABLE IF NOT EXISTS categories ("
    "    id          INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    name        TEXT NOT NULL UNIQUE,"
    "    description TEXT,"
    "    is_active   INTEGER NOT NULL DEFAULT 1 CHECK (is_active IN (0,1))"
    ")",

    "CREATE TABLE IF NOT EXISTS suppliers ("
    "    id                 INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    name               TEXT NOT NULL UNIQUE,"
    "    phone              TEXT,"
    "    contact_person     TEXT,"
    "    payment_terms_days INTEGER NOT NULL DEFAULT 0 CHECK (payment_terms_days >= 0),"
    "    balance_due_cents  INTEGER NOT NULL DEFAULT 0 "
    "        CHECK (balance_due_cents = CAST(balance_due_cents AS INTEGER)),"
    "    notes              TEXT,"
    "    is_active          INTEGER NOT NULL DEFAULT 1 CHECK (is_active IN (0,1))"
    ")",

    "CREATE TABLE IF NOT EXISTS payments ("
    "    id             INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    direction      TEXT NOT NULL CHECK (direction IN ('INBOUND_CUSTOMER','OUTBOUND_SUPPLIER')),"
    "    reference_type TEXT NOT NULL CHECK (reference_type IN ('SALE','SUPPLIER_BILL','DUE_REMINDER')),"
    "    reference_id   INTEGER,"
    "    amount_cents   INTEGER NOT NULL CHECK (amount_cents = CAST(amount_cents AS INTEGER)),"
    "    method         TEXT NOT NULL CHECK (method IN ('CASH','MOBILE_MONEY','CARD','BANK_TRANSFER')),"
    "    external_ref   TEXT,"
    "    paid_at        TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
    "    recorded_by    INTEGER REFERENCES users(id),"
    "    created_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE TABLE IF NOT EXISTS expenses ("
    "    id           INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    category     TEXT NOT NULL,"
    "    title        TEXT NOT NULL,"
    "    amount_cents INTEGER NOT NULL CHECK (amount_cents = CAST(amount_cents AS INTEGER)),"
    "    method       TEXT NOT NULL CHECK (method IN ('CASH','MOBILE_MONEY','CARD','BANK_TRANSFER')),"
    "    payee        TEXT,"
    "    notes        TEXT,"
    "    expense_date TEXT NOT NULL,"
    "    created_by   INTEGER REFERENCES users(id),"
    "    created_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE TABLE IF NOT EXISTS due_reminders ("
    "    id                 INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    party_type         TEXT NOT NULL CHECK (party_type IN ('CUSTOMER','SUPPLIER')),"
    "    party_name         TEXT NOT NULL,"
    "    supplier_id        INTEGER REFERENCES suppliers(id),"
    "    reference_code     TEXT,"
    "    total_amount_cents INTEGER NOT NULL "
    "        CHECK (total_amount_cents = CAST(total_amount_cents AS INTEGER)),"
    "    balance_due_cents  INTEGER NOT NULL "
    "        CHECK (balance_due_cents = CAST(balance_due_cents AS INTEGER)),"
    "    due_date           TEXT NOT NULL,"
    "    status             TEXT NOT NULL DEFAULT 'PENDING' "
    "        CHECK (status IN ('PENDING','OVERDUE','PAID')),"
    "    notes              TEXT,"
    "    created_at         TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE TABLE IF NOT EXISTS audit_logs ("
    "    id           INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    user_id      INTEGER REFERENCES users(id),"
    "    username     TEXT,"
    "    action_type  TEXT NOT NULL,"
    "    entity_type  TEXT NOT NULL,"
    "    entity_id    INTEGER,"
    "    details_json TEXT,"
    "    created_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE TABLE IF NOT EXISTS app_settings ("
    "    key   TEXT PRIMARY KEY,"
    "    value TEXT NOT NULL"
    ")",

    "CREATE INDEX IF NOT EXISTS idx_categories_active     ON categories(is_active)",
    "CREATE INDEX IF NOT EXISTS idx_suppliers_active      ON suppliers(is_active)",
    "CREATE INDEX IF NOT EXISTS idx_payments_paid_at      ON payments(paid_at)",
    "CREATE INDEX IF NOT EXISTS idx_payments_direction    ON payments(direction)",
    "CREATE INDEX IF NOT EXISTS idx_payments_reference    ON payments(reference_type, reference_id)",
    "CREATE INDEX IF NOT EXISTS idx_expenses_date         ON expenses(expense_date)",
    "CREATE INDEX IF NOT EXISTS idx_expenses_category     ON expenses(category)",
    "CREATE INDEX IF NOT EXISTS idx_due_status_due        ON due_reminders(status, due_date)",
    "CREATE INDEX IF NOT EXISTS idx_due_party             ON due_reminders(party_type, party_name)",
    "CREATE INDEX IF NOT EXISTS idx_audit_created         ON audit_logs(created_at)",
    "CREATE INDEX IF NOT EXISTS idx_audit_user            ON audit_logs(user_id)",
    "CREATE INDEX IF NOT EXISTS idx_audit_entity          ON audit_logs(entity_type, entity_id)",
};

// ---------------------------------------------------------------------------
// v2 — electrical product columns (additive only)
// ---------------------------------------------------------------------------
const std::vector<ColumnAddition> kV2Columns = {
    {"products", "category_id", "INTEGER REFERENCES categories(id)"},
    {"products", "supplier_id", "INTEGER REFERENCES suppliers(id)"},
    {"products", "unit_type",
     "TEXT NOT NULL DEFAULT 'PCS' CHECK (unit_type IN ('PCS','METER','ROLL','PACK','SET'))"},
    {"products", "nominal_voltage", "TEXT"},
    {"products", "current_or_wattage", "TEXT"},
    {"products", "brand", "TEXT"},
};

// ---------------------------------------------------------------------------
// v3 — user lifecycle + outbox traceability columns
// ---------------------------------------------------------------------------
const std::vector<ColumnAddition> kV3Columns = {
    {"users", "is_active", "INTEGER NOT NULL DEFAULT 1 CHECK (is_active IN (0,1))"},
    {"users", "created_at", "TEXT"},
    {"users", "last_login_at", "TEXT"},
    {"sync_queue", "entity_key", "TEXT"},
    {"sync_queue", "audit_id", "INTEGER REFERENCES audit_logs(id)"},
};

// ---------------------------------------------------------------------------
// v4 — backfill legacy data into the new structure
// ---------------------------------------------------------------------------
const std::vector<const char*> kV4Statements = {
    // Default category so every product can be linked to one.
    "INSERT OR IGNORE INTO categories (name, description, is_active) "
    "VALUES ('Uncategorised', 'Default category for products without one', 1)",

    // One category per distinct legacy products.category text value.
    "INSERT OR IGNORE INTO categories (name, description, is_active) "
    "SELECT DISTINCT TRIM(p.category), 'Migrated from the legacy product category', 1 "
    "FROM products p "
    "WHERE p.category IS NOT NULL AND TRIM(p.category) <> '' AND p.category_id IS NULL",

    // Link products to the migrated categories.
    "UPDATE products SET category_id = "
    "    (SELECT c.id FROM categories c WHERE c.name = TRIM(products.category)) "
    "WHERE category_id IS NULL AND products.category IS NOT NULL AND TRIM(products.category) <> ''",

    // Anything still unlinked falls back to the default category.
    "UPDATE products SET category_id = "
    "    (SELECT c.id FROM categories c WHERE c.name = 'Uncategorised') "
    "WHERE category_id IS NULL",

    // Legacy users get a creation timestamp.
    "UPDATE users SET created_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') "
    "WHERE created_at IS NULL OR created_at = ''",
};

// ---------------------------------------------------------------------------
// v5 — whole-unit quantity enforcement
//
// The legacy quantity columns pre-date the electrical shop and cannot gain a
// CHECK constraint without rebuilding the table. Triggers enforce the same
// rule additively (no destructive table rebuild) and keep the ledger intact.
// ---------------------------------------------------------------------------
const std::vector<const char*> kV5Statements = {
    "CREATE TRIGGER IF NOT EXISTS trg_inventory_balances_whole_units_ins "
    "BEFORE INSERT ON inventory_balances "
    "WHEN typeof(NEW.quantity_on_hand) <> 'integer' "
    "BEGIN SELECT RAISE(ABORT, 'inventory_balances.quantity_on_hand must be a whole number of units'); END",

    "CREATE TRIGGER IF NOT EXISTS trg_inventory_balances_whole_units_upd "
    "BEFORE UPDATE ON inventory_balances "
    "WHEN typeof(NEW.quantity_on_hand) <> 'integer' "
    "BEGIN SELECT RAISE(ABORT, 'inventory_balances.quantity_on_hand must be a whole number of units'); END",

    "CREATE TRIGGER IF NOT EXISTS trg_sale_items_whole_units_ins "
    "BEFORE INSERT ON sale_items "
    "WHEN typeof(NEW.quantity) <> 'integer' "
    "BEGIN SELECT RAISE(ABORT, 'sale_items.quantity must be a whole number of units'); END",

    "CREATE TRIGGER IF NOT EXISTS trg_sale_items_whole_units_upd "
    "BEFORE UPDATE ON sale_items "
    "WHEN typeof(NEW.quantity) <> 'integer' "
    "BEGIN SELECT RAISE(ABORT, 'sale_items.quantity must be a whole number of units'); END",

    "CREATE TRIGGER IF NOT EXISTS trg_stock_movements_whole_units_ins "
    "BEFORE INSERT ON stock_movements "
    "WHEN typeof(NEW.delta) <> 'integer' "
    "BEGIN SELECT RAISE(ABORT, 'stock_movements.delta must be a whole number of units'); END",

    "CREATE TRIGGER IF NOT EXISTS trg_stock_movements_whole_units_upd "
    "BEFORE UPDATE ON stock_movements "
    "WHEN typeof(NEW.delta) <> 'integer' "
    "BEGIN SELECT RAISE(ABORT, 'stock_movements.delta must be a whole number of units'); END",
};

// ---------------------------------------------------------------------------
// v6 — default shop settings
// ---------------------------------------------------------------------------
const std::vector<const char*> kV6Statements = {
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('shop_name', 'Electrical Store')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('shop_address', '')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('shop_phone', '')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('default_tax_bps', '0')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('currency_label', '$')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('receipt_header', 'ELECTRICAL STORE')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('receipt_footer', 'Thank you for your purchase')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('receipt_path', '')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('printer_path', '')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('low_stock_threshold', '10')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('csv_export_path', '')",
    // Stage 20: business-day timezone. '' = machine local (the safe default).
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('business_timezone', '')",
    // Stage 20 Phase 3a: PDF receipt directory. '' = no PDF (the default).
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('receipt_pdf_path', '')",
    // Stage 26.5a: VAT receipt identity fields. '' = not printed (the default).
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('vat_number', '')",
    "INSERT OR IGNORE INTO app_settings (key, value) VALUES ('business_pin', '')",
};

// ---------------------------------------------------------------------------
// v7 — electrical shop category defaults
//
// The sample catalog shipped in schema.sql is generic (Beverages, Bakery,
// Groceries). A real electrical shop needs its own starting buckets, so seed
// them here without removing or renaming any existing category (additive and
// idempotent: INSERT OR IGNORE on the UNIQUE name).
// ---------------------------------------------------------------------------
const std::vector<const char*> kV7Statements = {
    "INSERT OR IGNORE INTO categories (name, description, is_active) VALUES "
    "('Lighting',        'Lamps, bulbs, tubes and fixtures', 1)",
    "INSERT OR IGNORE INTO categories (name, description, is_active) VALUES "
    "('Wiring',          'Cables, conduit and trunking', 1)",
    "INSERT OR IGNORE INTO categories (name, description, is_active) VALUES "
    "('Switches & Sockets', 'Wall switches, sockets and plates', 1)",
    "INSERT OR IGNORE INTO categories (name, description, is_active) VALUES "
    "('Protection',      'Breakers, fuses, RCDs and surge devices', 1)",
    "INSERT OR IGNORE INTO categories (name, description, is_active) VALUES "
    "('Tools',           'Hand tools and testers', 1)",
    "INSERT OR IGNORE INTO categories (name, description, is_active) VALUES "
    "('Accessories',     'Plugs, connectors, tape and sundries', 1)",
};

// ---------------------------------------------------------------------------
// v8 — upgrade the seeded demo PIN to the salted KDF format
//
// schema.sql seeds admin/1234 with a SHA-256 hex digest. The login still
// accepts it, but a shipped database should not carry a known digest for the
// default PIN. The new hash is generated per database (random salt) and
// applied only when the row still holds the exact seed digest, so a changed
// PIN is never touched.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// v9 — shared reversals table
//
// One append-only table records partial and full reversals of payments, customer
// credit payments and supplier-bill payments. The original row is never modified
// or deleted; the reversal rows are what the reports net out. `amount_cents > 0`
// and a non-blank reason are enforced by the schema as well as the repository.
// ---------------------------------------------------------------------------
const std::vector<const char*> kV9Statements = {
    "CREATE TABLE IF NOT EXISTS reversals ("
    "    id             INTEGER PRIMARY KEY,"
    "    entity_type    TEXT NOT NULL CHECK "
    "        (entity_type IN ('PAYMENT','CUSTOMER_PAYMENT','SUPPLIER_BILL_PAYMENT')),"
    "    entity_id      INTEGER NOT NULL,"
    "    amount_cents   INTEGER NOT NULL CHECK (amount_cents > 0),"
    "    reason         TEXT NOT NULL CHECK (length(trim(reason)) > 0),"
    "    reversed_by_id INTEGER NOT NULL REFERENCES users(id),"
    "    created_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",
    "CREATE INDEX IF NOT EXISTS idx_reversals_entity ON reversals(entity_type, entity_id)",
    "CREATE INDEX IF NOT EXISTS idx_reversals_created ON reversals(created_at)",
};

// ---------------------------------------------------------------------------
// v10 — customer credit accounts
//
// Customers are a new table (the till had none). The ledger is append-only: a
// positive amount_cents charges the account (debit/owed by the customer), a
// negative amount payments it down. The balance is always SUM(amount_cents), so
// customer credit never touches `payments` and never counts as cash.
//
// Credit sales use a nullable sales.credit_customer_id rather than a CREDIT
// tender_type, because the base schema CHECK is non-alterable in SQLite and the
// rebuild would cascade sale_items. credit_limit_cents = 0 means "no credit
// allowed": no charge may be posted against such a customer.
//
// A customer payment writes a customer_ledger PAYMENT row and an inbound
// `payments` row, linked by the nullable payments.customer_payment_id (a shared
// `reversals` row with entity_type = 'CUSTOMER_PAYMENT' points at the ledger
// row, and the payments row is reachable from it through that link).
// ---------------------------------------------------------------------------
const std::vector<const char*> kV10Statements = {
    "CREATE TABLE IF NOT EXISTS customers ("
    "    id                 INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    name               TEXT NOT NULL,"
    "    phone              TEXT,"
    "    notes              TEXT,"
    "    credit_limit_cents INTEGER NOT NULL DEFAULT 0 "
    "        CHECK (credit_limit_cents >= 0),"
    "    is_active          INTEGER NOT NULL DEFAULT 1 CHECK (is_active IN (0,1)),"
    "    created_at         TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE TABLE IF NOT EXISTS customer_ledger ("
    "    id          INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    customer_id INTEGER NOT NULL REFERENCES customers(id),"
    "    sale_id     INTEGER REFERENCES sales(id),"
    "    amount_cents INTEGER NOT NULL CHECK (amount_cents <> 0),"
    "    kind        TEXT NOT NULL CHECK (kind IN ('CHARGE','PAYMENT')),"
    "    user_id     INTEGER NOT NULL REFERENCES users(id),"
    "    created_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE INDEX IF NOT EXISTS idx_customer_ledger_customer "
    "    ON customer_ledger(customer_id, id)",
    "CREATE INDEX IF NOT EXISTS idx_customer_ledger_sale ON customer_ledger(sale_id)",
    "CREATE INDEX IF NOT EXISTS idx_customers_name ON customers(name)",
};

// ---------------------------------------------------------------------------
// v11 — locations and inter-location stock transfers
//
// A transfer moves whole units between two locations as a pair of stock
// movements (TRANSFER_OUT / TRANSFER_IN) with the same transfer id. Cost and
// valuation stay global (products.cost_price_cents), so a transfer is
// valuation-neutral; per-location cost is a future item.
// ---------------------------------------------------------------------------
// A sale is "on account" when credit_customer_id is not NULL; tender_type stays
// in the base CHECK's vocabulary ('CASH' for a credit sale) so the existing
// reports and tests keep working. Additive column only.
const std::vector<ColumnAddition> kV10Columns = {
    {"sales", "credit_customer_id", "INTEGER REFERENCES customers(id)"},
    // A customer payment is settled by one shared reversals row; the link is
    // stored here so the ledger row can be reversed and the cash entry found.
    {"payments", "customer_payment_id",
     "INTEGER REFERENCES customer_ledger(id)"},
};

const std::vector<const char*> kV11Statements = {
    "CREATE TABLE IF NOT EXISTS locations ("
    "    id         INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    name       TEXT NOT NULL UNIQUE,"
    "    is_active  INTEGER NOT NULL DEFAULT 1 CHECK (is_active IN (0,1)),"
    "    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE TABLE IF NOT EXISTS stock_transfers ("
    "    id             INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    reference      TEXT NOT NULL UNIQUE,"
    "    from_location  INTEGER NOT NULL REFERENCES locations(id),"
    "    to_location    INTEGER NOT NULL REFERENCES locations(id),"
    "    user_id        INTEGER NOT NULL REFERENCES users(id),"
    "    created_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
    "    CHECK (from_location <> to_location)"
    ")",

    "CREATE TABLE IF NOT EXISTS stock_transfer_lines ("
    "    id          INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    transfer_id INTEGER NOT NULL REFERENCES stock_transfers(id) ON DELETE CASCADE,"
    "    product_id  INTEGER NOT NULL REFERENCES products(id),"
    "    quantity    INTEGER NOT NULL CHECK (quantity > 0)"
    ")",

    "CREATE INDEX IF NOT EXISTS idx_transfer_lines_transfer "
    "    ON stock_transfer_lines(transfer_id)",
    "INSERT OR IGNORE INTO locations (name) VALUES ('Main')",
};

// ---------------------------------------------------------------------------
// v12 — purchase orders
//
// Lifecycle DRAFT -> SENT -> RECEIVED / CANCELLED. Receiving writes PO_RECEIVE
// stock movements atomically and does NOT create a supplier bill or move the
// supplier balance (decided 2026-12-12).
// ---------------------------------------------------------------------------
const std::vector<const char*> kV12Statements = {
    "CREATE TABLE IF NOT EXISTS purchase_orders ("
    "    id              INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    reference       TEXT NOT NULL UNIQUE,"
    "    supplier_id     INTEGER NOT NULL REFERENCES suppliers(id),"
    "    status          TEXT NOT NULL DEFAULT 'DRAFT' "
    "        CHECK (status IN ('DRAFT','SENT','RECEIVED','CANCELLED')),"
    "    total_cents     INTEGER NOT NULL DEFAULT 0 CHECK (total_cents >= 0),"
    "    notes           TEXT,"
    "    created_by      INTEGER REFERENCES users(id),"
    "    received_by     INTEGER REFERENCES users(id),"
    "    created_at      TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
    "    received_at     TEXT"
    ")",

    "CREATE TABLE IF NOT EXISTS purchase_order_lines ("
    "    id                 INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    purchase_order_id  INTEGER NOT NULL "
    "        REFERENCES purchase_orders(id) ON DELETE CASCADE,"
    "    product_id         INTEGER NOT NULL REFERENCES products(id),"
    "    quantity           INTEGER NOT NULL CHECK (quantity > 0),"
    "    unit_cost_cents    INTEGER NOT NULL CHECK (unit_cost_cents >= 0)"
    ")",

    "CREATE INDEX IF NOT EXISTS idx_po_status ON purchase_orders(status, id)",
    "CREATE INDEX IF NOT EXISTS idx_po_lines_po ON purchase_order_lines(purchase_order_id)",
};

// ---------------------------------------------------------------------------
// v13 — supplier bills and their payments
//
// A bill is created by hand (or later from a PO). Paying it writes a
// supplier_bill_payments row inside the same transaction as the supplier
// balance reduction; reversals for those payments use the shared reversals
// table with entity_type = 'SUPPLIER_BILL_PAYMENT'.
// ---------------------------------------------------------------------------
const std::vector<const char*> kV13Statements = {
    "CREATE TABLE IF NOT EXISTS supplier_bills ("
    "    id                 INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    supplier_id        INTEGER NOT NULL REFERENCES suppliers(id),"
    "    reference          TEXT NOT NULL UNIQUE,"
    "    bill_date          TEXT NOT NULL,"
    "    due_date           TEXT,"
    "    total_amount_cents INTEGER NOT NULL CHECK (total_amount_cents > 0),"
    "    balance_due_cents  INTEGER NOT NULL "
    "        CHECK (balance_due_cents >= 0 AND balance_due_cents <= total_amount_cents),"
    "    status             TEXT NOT NULL DEFAULT 'OPEN' "
    "        CHECK (status IN ('OPEN','PAID','CANCELLED')),"
    "    notes              TEXT,"
    "    created_by         INTEGER REFERENCES users(id),"
    "    created_at         TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE TABLE IF NOT EXISTS supplier_bill_payments ("
    "    id          INTEGER PRIMARY KEY AUTOINCREMENT,"
    "    bill_id     INTEGER NOT NULL REFERENCES supplier_bills(id),"
    "    amount_cents INTEGER NOT NULL CHECK (amount_cents > 0),"
    "    method      TEXT NOT NULL CHECK "
    "        (method IN ('CASH','MOBILE_MONEY','CARD','BANK_TRANSFER')),"
    "    external_ref TEXT,"
    "    paid_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
    "    recorded_by INTEGER REFERENCES users(id),"
    "    created_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",

    "CREATE INDEX IF NOT EXISTS idx_supplier_bills_supplier "
    "    ON supplier_bills(supplier_id, status)",
    "CREATE INDEX IF NOT EXISTS idx_supplier_bill_payments_bill "
    "    ON supplier_bill_payments(bill_id)",
};

// ---------------------------------------------------------------------------
// v14/v15 (17a-1) — location dimension
//
// inventory_balances and stock_movements gain a nullable location_id. Every
// existing row is backfilled to the seeded 'Main' location, then a unique index
// on (product_id, location_id) enforces one balance per product per location.
// The old product_id primary key stays until the sanctioned 17a-3 rebuild.
// ---------------------------------------------------------------------------
const std::vector<ColumnAddition> kV14Columns = {
    {"inventory_balances", "location_id", "INTEGER REFERENCES locations(id)"},
    {"stock_movements", "location_id", "INTEGER REFERENCES locations(id)"},
};

const std::vector<const char*> kV15Statements = {
    "INSERT OR IGNORE INTO locations (name) VALUES ('Main')",
    "UPDATE inventory_balances SET location_id = (SELECT id FROM locations WHERE name = 'Main') "
    "WHERE location_id IS NULL",
    "UPDATE stock_movements SET location_id = (SELECT id FROM locations WHERE name = 'Main') "
    "WHERE location_id IS NULL",
    "CREATE UNIQUE INDEX IF NOT EXISTS idx_inventory_balances_product_location "
    "    ON inventory_balances(product_id, location_id)",
    "CREATE INDEX IF NOT EXISTS idx_stock_movements_location "
    "    ON stock_movements(location_id)",
};

std::string seed_pin_upgrade_sql() {
    return "UPDATE users SET password_hash = '" + pos::core::hash_pin("1234") +
           "' WHERE username = 'admin' AND password_hash = "
           "'03ac674216f3e15c761ee1a5e255f067953623c8b388b4459e13f978d7c846f4'";
}

// ---------------------------------------------------------------------------
// v17 — users.must_change_pin (B4)
//
// The seeded admin/1234 is a known default: anyone who has seen the README can
// sign in as Manager. This flag forces a PIN change at first sign-in. It is an
// additive column defaulting to 0, so only the seeded admin row is backfilled to
// 1; every other user (and every user created later) is unaffected.
//
// A user whose hash is still the original seed digest is treated as "especially
// seeded": if the manager reset the PIN to 1234 in an old database, that hash
// was already upgraded to KDF by v8 and cannot be recognised, so the backfill is
// deliberately narrowed to the username. Re-running is harmless (idempotent:
// the column is added once, and the UPDATE matches only admin).
const std::vector<ColumnAddition> kV17Columns = {
    {"users", "must_change_pin", "INTEGER NOT NULL DEFAULT 0 CHECK (must_change_pin IN (0,1))"},
};

// NOTE: no statement may touch must_change_pin here. The migrator applies a
// step's `statements` before its `columns`, so an UPDATE would run before the
// column exists. The backfill lives in the v17-branch below apply_pending.
const std::vector<const char*> kV17Statements = {};

// ---------------------------------------------------------------------------
// v18 (19b-2) — expense reversals, additive.
//
// A fresh table: the shared Stage 15 `reversals` table CHECKs its entity_type
// and SQLite cannot ALTER a CHECK, so adding 'EXPENSE' there would rebuild the
// table every prior reversal depends on. This is a deliberate fourth reversal
// store; unifying the stores is a later arc (see stages/stage-19b.md). The
// expense row itself is never modified or deleted.
//
// No backfill: a fresh table has no existing rows, so the migrator-order rule
// (statements run before column adds) cannot fire here.
const std::vector<const char*> kV18Statements = {
    "CREATE TABLE IF NOT EXISTS expense_reversals ("
    "    id             INTEGER PRIMARY KEY,"
    "    expense_id     INTEGER NOT NULL REFERENCES expenses(id),"
    "    amount_cents   INTEGER NOT NULL CHECK (amount_cents > 0),"
    "    reason         TEXT NOT NULL CHECK (length(trim(reason)) > 0),"
    "    reversed_by_id INTEGER NOT NULL REFERENCES users(id),"
    "    created_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")",
    "CREATE INDEX IF NOT EXISTS idx_expense_reversals_expense "
    "    ON expense_reversals(expense_id)",
    "CREATE INDEX IF NOT EXISTS idx_expense_reversals_created "
    "    ON expense_reversals(created_at)",
};

std::vector<MigrationStep> build_steps() {
    std::vector<MigrationStep> steps;
    steps.push_back({1, "core_shop_tables", kV1Statements, {}});
    steps.push_back({2, "electrical_product_columns", {}, kV2Columns});
    steps.push_back({3, "user_lifecycle_and_outbox_columns", {}, kV3Columns});
    steps.push_back({4, "legacy_backfill", kV4Statements, {}});
    steps.push_back({5, "whole_unit_quantities", kV5Statements, {}});
    steps.push_back({6, "default_shop_settings", kV6Statements, {}});
    steps.push_back({7, "electrical_category_defaults", kV7Statements, {}});

    // v8 needs the seed digest as a parameter (a generated salt), so it is a
    // statement assembled here rather than a static literal in the list above.
    steps.push_back({8, "upgrade_seed_pin_to_kdf", {}, {}});

    // v9 — shared reversals table. Additive: a new table and index only; the
    // original payment/bill rows stay immutable (see ReversalRepository).
    steps.push_back({9, "shared_reversals_table", kV9Statements, {}});

    // v10 — customer credit accounts. The credit_customer_id column is a plain
    // additive column on sales; see kV10Columns for why it is not a tender type.
    steps.push_back({10, "customer_credit_accounts", kV10Statements, kV10Columns});

    // v11 — locations and inter-location stock transfers.
    steps.push_back({11, "locations_and_stock_transfers", kV11Statements, {}});

    // v12 — purchase orders.
    steps.push_back({12, "purchase_orders", kV12Statements, {}});

    // v13 — supplier bills and their payments.
    steps.push_back({13, "supplier_bills", kV13Statements, {}});

    // v14 (17a-1) — location dimension, additive: nullable columns plus a
    // backfill to 'Main' and a unique index. The inventory_balances primary key
    // is NOT changed here; that is the sanctioned rebuild in 17a-3.
    steps.push_back({14, "location_dimension", {}, kV14Columns});
    steps.push_back({15, "location_backfill", kV15Statements, {}});

    // v16 (17a-3) — inventory and movement location columns: the sanctioned
    // table rebuild. Its SQL runs through apply_up_to() so the pre/post row
    // counts, the foreign_key_check and the rollback are all in one place.
    steps.push_back({16, "inventory_location_keys", {}, {}});

    // v17 (B4) — must-change-PIN flag. Additive: one column with a default of 0,
    // backfilled to 1 for the seeded admin row only. The PIN hashing itself is
    // untouched (stronger hashing is a separate item).
    steps.push_back({17, "users_must_change_pin", kV17Statements, kV17Columns});

    // v18 (19b-2) — additive expense_reversals table (no backfill).
    steps.push_back({18, "expense_reversals", kV18Statements, {}});
    return steps;
}

// ---------------------------------------------------------------------------
// v16 — inventory_balances and stock_movements with a real location key
//
// SQLite cannot change a primary key in place, so both tables are rebuilt:
//   inventory_balances: PRIMARY KEY (product_id, location_id), location_id NOT NULL
//   stock_movements:    location_id NOT NULL
// Every existing row is copied and any NULL location_id is backfilled to Main.
// The whole rebuild runs inside the migrator's BEGIN IMMEDIATE. The v5
// whole-unit triggers are dropped with the tables and recreated.
//
// Guards (Condition 1 of the 17a-3 review):
//   * sale_items and products counts are taken before and after; a drop in
//     sale_items would mean a cascade reached the ledger, so it ROLLBACKs and
//     stops with an error instead of committing a partial or lossy migration;
//   * PRAGMA foreign_key_check must return zero rows before COMMIT;
//   * inventory_balances / stock_movements row counts must be unchanged.
// ---------------------------------------------------------------------------
void rebuild_inventory_location_keys(DatabaseManager& db) {
    const auto main_id = [&] {
        Stmt q(db, "SELECT id FROM locations WHERE name = 'Main' LIMIT 1");
        if (!q.step()) throw std::runtime_error("v16: no Main location to backfill to");
        return q.col_i64(0);
    }();

    const std::int64_t sales_before       = db.scalar_int("SELECT COUNT(*) FROM sales");
    const std::int64_t sale_items_before  = db.scalar_int("SELECT COUNT(*) FROM sale_items");
    const std::int64_t products_before    = db.scalar_int("SELECT COUNT(*) FROM products");
    const std::int64_t balances_before    =
        db.scalar_int("SELECT COUNT(*) FROM inventory_balances");
    const std::int64_t movements_before   =
        db.scalar_int("SELECT COUNT(*) FROM stock_movements");

    Transaction tx(db);

    // --- inventory_balances: composite primary key --------------------------
    db.exec(
        "CREATE TABLE inventory_balances_rebuild ("
        "    product_id       INTEGER NOT NULL REFERENCES products(id) ON DELETE CASCADE,"
        "    location_id      INTEGER NOT NULL REFERENCES locations(id),"
        "    quantity_on_hand INTEGER NOT NULL DEFAULT 0,"
        "    updated_at       TEXT,"
        "    PRIMARY KEY (product_id, location_id)"
        ")");
    {
        Stmt copy(db, "INSERT INTO inventory_balances_rebuild "
                      "    (product_id, location_id, quantity_on_hand, updated_at) "
                      "SELECT product_id, COALESCE(location_id, ?1), quantity_on_hand, updated_at "
                      "FROM inventory_balances");
        copy.bind(1, main_id);
        copy.step();
    }
    db.exec("DROP TABLE inventory_balances");
    db.exec("ALTER TABLE inventory_balances_rebuild RENAME TO inventory_balances");
    // The old unique index is now the primary key itself.
    db.exec("DROP INDEX IF EXISTS idx_inventory_balances_product_location");
    db.exec("CREATE INDEX IF NOT EXISTS idx_inventory_balances_location "
            "    ON inventory_balances(location_id)");
    db.exec("CREATE TRIGGER trg_inventory_balances_whole_units_ins "
            "BEFORE INSERT ON inventory_balances "
            "WHEN typeof(NEW.quantity_on_hand) <> 'integer' "
            "BEGIN SELECT RAISE(ABORT, 'inventory_balances.quantity_on_hand must be a whole "
            "number of units'); END");
    db.exec("CREATE TRIGGER trg_inventory_balances_whole_units_upd "
            "BEFORE UPDATE ON inventory_balances "
            "WHEN typeof(NEW.quantity_on_hand) <> 'integer' "
            "BEGIN SELECT RAISE(ABORT, 'inventory_balances.quantity_on_hand must be a whole "
            "number of units'); END");

    // --- stock_movements: location_id NOT NULL ---------------------------------
    db.exec(
        "CREATE TABLE stock_movements_rebuild ("
        "    id          INTEGER PRIMARY KEY AUTOINCREMENT,"
        "    product_id  INTEGER NOT NULL REFERENCES products(id),"
        "    location_id INTEGER NOT NULL REFERENCES locations(id),"
        "    delta       INTEGER NOT NULL,"
        "    reason      TEXT NOT NULL,"
        "    reference   TEXT,"
        "    user_id     INTEGER REFERENCES users(id),"
        "    created_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
        ")");
    {
        Stmt copy(db, "INSERT INTO stock_movements_rebuild "
                      "    (id, product_id, location_id, delta, reason, reference, user_id, "
                      "     created_at) "
                      "SELECT id, product_id, COALESCE(location_id, ?1), delta, reason, "
                      "       reference, user_id, created_at "
                      "FROM stock_movements");
        copy.bind(1, main_id);
        copy.step();
    }
    db.exec("DROP TABLE stock_movements");
    db.exec("ALTER TABLE stock_movements_rebuild RENAME TO stock_movements");
    db.exec("CREATE INDEX IF NOT EXISTS idx_stock_movements_prod "
            "    ON stock_movements(product_id)");
    db.exec("CREATE INDEX IF NOT EXISTS idx_stock_movements_location "
            "    ON stock_movements(location_id)");
    db.exec("CREATE TRIGGER trg_stock_movements_whole_units_ins "
            "BEFORE INSERT ON stock_movements "
            "WHEN typeof(NEW.delta) <> 'integer' "
            "BEGIN SELECT RAISE(ABORT, 'stock_movements.delta must be a whole number of units'); "
            "END");
    db.exec("CREATE TRIGGER trg_stock_movements_whole_units_upd "
            "BEFORE UPDATE ON stock_movements "
            "WHEN typeof(NEW.delta) <> 'integer' "
            "BEGIN SELECT RAISE(ABORT, 'stock_movements.delta must be a whole number of units'); "
            "END");

    // --- pre-COMMIT guards -----------------------------------------------------
    // A cascade that reached sale_items would be silent data loss: refuse.
    const std::int64_t sale_items_after = db.scalar_int("SELECT COUNT(*) FROM sale_items");
    if (sale_items_after != sale_items_before)
        throw std::runtime_error(
            "v16: sale_items rows changed during the rebuild (" +
            std::to_string(sale_items_before) + " -> " + std::to_string(sale_items_after) +
            "); a cascade reached the ledger, rolling back");

    if (db.scalar_int("SELECT COUNT(*) FROM sales") != sales_before ||
        db.scalar_int("SELECT COUNT(*) FROM products") != products_before ||
        db.scalar_int("SELECT COUNT(*) FROM inventory_balances") != balances_before ||
        db.scalar_int("SELECT COUNT(*) FROM stock_movements") != movements_before)
        throw std::runtime_error("v16: a row count changed during the rebuild; rolling back");

    // foreign_key_check returns one row per violation, or none.
    {
        Stmt q(db, "PRAGMA foreign_key_check");
        if (q.step())
            throw std::runtime_error("v16: foreign_key_check reported a violation; rolling back");
    }

    tx.commit();
}

// Records the schema version in both PRAGMA user_version (authoritative,
// transactional) and app_settings.schema_version (human readable).
void record_version(DatabaseManager& db, int version) {
    db.exec("PRAGMA user_version = " + std::to_string(version) + ";");
    if (db.has_table("app_settings")) {
        db.exec("INSERT INTO app_settings (key, value) VALUES ('schema_version', '" +
                std::to_string(version) + "') "
                "ON CONFLICT(key) DO UPDATE SET value = excluded.value;");
    }
}

} // namespace

int Migrator::target_version() {
    const auto steps = build_steps();
    return steps.empty() ? 0 : steps.back().version;
}

int Migrator::current_version() const {
    // PRAGMA user_version is a 32-bit signed integer stored in the database
    // header; it is transactional and needs no table to exist.
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_.raw(), "PRAGMA user_version;", -1, &st, nullptr) != SQLITE_OK)
        return 0;
    int version = 0;
    if (sqlite3_step(st) == SQLITE_ROW)
        version = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return version;
}

std::vector<std::string> Migrator::known_steps() {
    std::vector<std::string> names;
    for (const auto& s : build_steps())
        names.push_back(std::to_string(s.version) + ": " + s.name);
    return names;
}

int Migrator::apply_pending() {
    return apply_up_to(target_version());
}

int Migrator::apply_up_to(int target) {
    applied_.clear();

    const auto steps = build_steps();
    int version = current_version();

    for (const auto& step : steps) {
        if (step.version > target) break;
        if (step.version <= version) continue;

        // v16 rebuilds two tables and must validate the copy before COMMIT, so
        // it manages its own transaction (including record_version + guards).
        if (step.version == 16) {
            rebuild_inventory_location_keys(db_);
            record_version(db_, step.version);
            version = step.version;
            applied_.push_back(step.name);
            continue;
        }

        // Each step is atomic: either the whole step lands or none of it does.
        Transaction tx(db_);

        for (const char* sql : step.statements)
            db_.exec(sql);

        // v8: rehash the untouched seed PIN (see seed_pin_upgrade_sql()).
        if (step.version == 8)
            db_.exec(seed_pin_upgrade_sql());

        for (const auto& col : step.columns) {
            if (db_.has_column(col.table, col.column)) continue;
            db_.exec(std::string("ALTER TABLE ") + col.table + " ADD COLUMN " +
                     col.column + " " + col.definition + ";");
        }

        // v17: after the additive column exists, flag the seeded admin only. The
        // UPDATE cannot live in step.statements, which run before step.columns.
        if (step.version == 17)
            db_.exec("UPDATE users SET must_change_pin = 1 WHERE username = 'admin'");

        record_version(db_, step.version);
        tx.commit();

        version = step.version;
        applied_.push_back(step.name);
    }

    return version;
}

} // namespace pos::db
