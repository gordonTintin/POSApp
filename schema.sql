-- POS schema — offline-first, integer minor-unit currency, ACID ledger
--
-- This file is the BASE schema (migration version 0). Everything introduced
-- after that baseline (electrical-shop tables, electrical product columns,
-- user lifecycle columns, outbox traceability columns, legacy backfills,
-- whole-unit quantity enforcement and default shop settings) is applied by
-- the versioned migrator in src/db/Migration.cpp.
--
-- Applying this file is idempotent: it is executed on every startup and must
-- never fail or overwrite existing data.
PRAGMA journal_mode=WAL;
PRAGMA foreign_keys=ON;

CREATE TABLE IF NOT EXISTS users (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    username      TEXT UNIQUE NOT NULL,
    password_hash TEXT NOT NULL,               -- SHA-256 hex of PIN/password
    role          TEXT NOT NULL CHECK (role IN ('Cashier','Manager'))
);

CREATE TABLE IF NOT EXISTS products (
    id                 INTEGER PRIMARY KEY AUTOINCREMENT,
    sku                TEXT UNIQUE NOT NULL,
    barcode            TEXT UNIQUE,
    name               TEXT NOT NULL,
    category           TEXT,
    cost_price_cents   INTEGER NOT NULL,      -- int64 minor units
    selling_price_cents INTEGER NOT NULL,
    tax_rate_bps       INTEGER NOT NULL DEFAULT 0,   -- basis points, e.g. 1500 = 15%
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
    delta      INTEGER NOT NULL,               -- negative = out of stock
    reason     TEXT NOT NULL,                  -- SALE | VOID_RESTORE | RESTOCK | DAMAGE | COUNT_CORRECTION | RETURN
    reference  TEXT,
    user_id    INTEGER REFERENCES users(id),
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);

-- Outbox pattern for future cloud sync
CREATE TABLE IF NOT EXISTS sync_queue (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    entity_type  TEXT NOT NULL,
    entity_id    INTEGER NOT NULL,
    operation    TEXT NOT NULL,                -- CREATE | UPDATE | DELETE
    payload_json TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);

CREATE INDEX IF NOT EXISTS idx_sales_created        ON sales(created_at);
CREATE INDEX IF NOT EXISTS idx_sales_cashier        ON sales(cashier_id);
CREATE INDEX IF NOT EXISTS idx_sales_status         ON sales(status);
-- Composite index for the dashboard queries: they always filter on status
-- and then narrow to a UTC day range.
CREATE INDEX IF NOT EXISTS idx_sales_status_created ON sales(status, created_at);
CREATE INDEX IF NOT EXISTS idx_sale_items_sale      ON sale_items(sale_id);
CREATE INDEX IF NOT EXISTS idx_sale_items_product   ON sale_items(product_id);
CREATE INDEX IF NOT EXISTS idx_stock_movements_prod ON stock_movements(product_id);
CREATE INDEX IF NOT EXISTS idx_products_barcode     ON products(barcode);
CREATE INDEX IF NOT EXISTS idx_sync_pending         ON sync_queue(entity_type, entity_id);

-- Seed: default Manager account admin / PIN 1234 (SHA-256 of "1234")
INSERT INTO users (username, password_hash, role)
SELECT 'admin', '03ac674216f3e15c761ee1a5e255f067953623c8b388b4459e13f978d7c846f4', 'Manager'
WHERE NOT EXISTS (SELECT 1 FROM users WHERE username = 'admin');

-- Seed: sample catalog + opening stock.
-- INSERT OR IGNORE makes schema application idempotent: safe to run on every
-- launch. Existing rows (including user edits to price/stock) are never
-- overwritten.
INSERT OR IGNORE INTO products (sku, barcode, name, category, cost_price_cents, selling_price_cents, tax_rate_bps, reorder_level, is_active) VALUES
 ('SKU-001', '6291234500011', 'Coffee 250g', 'Beverages', 150, 300, 1500, 10, 1),
 ('SKU-002', '6291234500028', 'Bread Loaf',  'Bakery',      80, 150,  500, 20, 1),
 ('SKU-003', '6291234500035', 'Sugar 1kg',   'Groceries',  400, 650,    0,  5, 1);

INSERT OR IGNORE INTO inventory_balances (product_id, quantity_on_hand, updated_at)
SELECT id, 100, strftime('%Y-%m-%dT%H:%M:%fZ','now')
FROM products WHERE sku IN ('SKU-001','SKU-002','SKU-003');

-- Outbox traceability: every sync_queue row is keyed by (entity_type,
-- entity_id). SALE rows point at sales.id; STOCK_MOVEMENT rows point at the
-- real stock_movements.id (emitted by SalesRepository/ProductRepository), and
-- payload_json repeats the business reference (receipt_no or adjustment ref)
-- so a cloud worker can reconcile without guessing. idx_sync_pending already
-- indexes (entity_type, entity_id) for retry/replay lookups.
