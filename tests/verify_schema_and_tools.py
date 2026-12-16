"""Offline verification for the POS scaffold.

No C++ compiler exists on this host, so this verifies what can be executed
here: schema.sql applies cleanly, the record_sale/void_sale SQL semantics
(mirroring SalesRepository.cpp transaction-for-transaction) produce correct
integer money math and stock balances, and the hermes_tools Python module
reads the DB read-only and returns sane JSON.

Run: python tests/verify_schema_and_tools.py
"""
import json
import os
import sqlite3
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCHEMA = os.path.join(ROOT, "schema.sql")
DB = os.path.join(ROOT, "tests", "pos_test.db")

if os.path.exists(DB):
    os.remove(DB)

con = sqlite3.connect(DB)
schema_sql = open(SCHEMA, encoding="utf-8").read()
con.executescript(schema_sql)
# Applying the schema twice must be a no-op for seeds (idempotent startup).
con.executescript(schema_sql)
con.execute("PRAGMA foreign_keys=ON;")
assert con.execute("PRAGMA journal_mode;").fetchone()[0].lower() == "wal"
assert con.execute("SELECT COUNT(*) FROM products").fetchone()[0] == 3
assert con.execute("SELECT COUNT(*) FROM inventory_balances").fetchone()[0] == 3
assert con.execute("SELECT COUNT(*) FROM users WHERE username='admin'").fetchone()[0] == 1

# --- simulate record_sale(admin=1): 2x SKU-001, 1x SKU-002, discount 50, cash 2000
con.execute("BEGIN IMMEDIATE;")
prods = {r[1]: r for r in con.execute(
    "SELECT id, sku, cost_price_cents, selling_price_cents, tax_rate_bps FROM products")}
p1, p2 = prods["SKU-001"], prods["SKU-002"]
lines = [(p1, 2), (p2, 1)]
subtotal = sum(p[3] * q for p, q in lines)              # 600 + 150 = 750
discount = 50
alloc = 0
resolved = []
for i, (p, q) in enumerate(lines):
    d = discount - alloc if i == len(lines) - 1 else (discount * p[3] * q) // subtotal
    alloc += d
    gross = p[3] * q
    resolved.append((p, q, gross - d, d))
tax_total = sum((lt * p[4]) // 10000 for p, q, lt, d in resolved)   # 84 + 7 = 91
grand = subtotal - discount + tax_total                             # 791
change = 2000 - grand                                               # 1209
assert (subtotal, tax_total, grand, change) == (750, 91, 791, 1209), (subtotal, tax_total, grand, change)

cur = con.execute(
    "INSERT INTO sales (receipt_no, cashier_id, subtotal_cents, discount_total_cents, "
    "tax_total_cents, grand_total_cents, tender_type, tendered_amount_cents, change_due_cents, status) "
    "VALUES ('RCP-TEST-000001', 1, ?, ?, ?, ?, 'CASH', 2000, ?, 'COMPLETED')",
    (subtotal, discount, tax_total, grand, change))
sale_id = cur.lastrowid
movement_ids = []
for p, q, lt, d in resolved:
    con.execute(
        "INSERT INTO sale_items (sale_id, product_id, sku, quantity, unit_price_cents, "
        "unit_cost_cents, tax_rate_bps, discount_cents, line_total_cents) VALUES (?,?,?,?,?,?,?,?,?)",
        (sale_id, p[0], p[1], q, p[3], p[2], p[4], d, lt))
    mv = con.execute("INSERT INTO stock_movements (product_id, delta, reason, reference, user_id) "
                     "VALUES (?,?,'SALE','RCP-TEST-000001',1)", (p[0], -q))
    movement_ids.append(mv.lastrowid)
    con.execute("UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand - ? "
                "WHERE product_id = ?", (q, p[0]))
    assert con.execute("SELECT changes()").fetchone()[0] == 1
con.execute("INSERT INTO sync_queue (entity_type, entity_id, operation, payload_json) "
            "VALUES ('sale', ?, 'CREATE', '{}')", (sale_id,))
# Outbox traceability: each movement is keyed by its own stock_movements.id.
for mv_id in movement_ids:
    con.execute("INSERT INTO sync_queue (entity_type, entity_id, operation, payload_json) "
                "VALUES ('stock_movement', ?, 'CREATE', '{}')", (mv_id,))
con.execute("COMMIT;")
assert len(movement_ids) == 2 and len(set(movement_ids)) == 2

bal = dict(con.execute("SELECT sku, quantity_on_hand FROM products p "
                       "JOIN inventory_balances b ON b.product_id=p.id").fetchall())
assert bal["SKU-001"] == 98 and bal["SKU-002"] == 99, bal

outbox_moves = [r[0] for r in con.execute(
    "SELECT entity_id FROM sync_queue WHERE entity_type='stock_movement'").fetchall()]
assert sorted(outbox_moves) == sorted(movement_ids), outbox_moves

# --- simulate void_sale(sale_id, manager_id=1, reason)
con.execute("BEGIN IMMEDIATE;")
con.execute("UPDATE sales SET status='VOIDED', voided_by_id=1, void_reason='test void' WHERE id=?", (sale_id,))
for pid, q in con.execute("SELECT product_id, quantity FROM sale_items WHERE sale_id=?", (sale_id,)):
    con.execute("INSERT INTO stock_movements (product_id, delta, reason, reference, user_id) "
                "VALUES (? ,?,'VOID_RESTORE','RCP-TEST-000001',1)", (pid, q))
    con.execute("UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand + ? WHERE product_id = ?", (q, pid))
con.execute("INSERT INTO sync_queue (entity_type, entity_id, operation, payload_json) "
            "VALUES ('sale', ?, 'UPDATE', '{\"status\":\"VOIDED\"}')", (sale_id,))
con.execute("COMMIT;")
bal = dict(con.execute("SELECT sku, quantity_on_hand FROM products p "
                       "JOIN inventory_balances b ON b.product_id=p.id").fetchall())
assert bal["SKU-001"] == 100 and bal["SKU-002"] == 100, bal

# --- one more COMPLETED sale so the daily summary is non-zero; force low stock on SKU-003
con.execute("BEGIN IMMEDIATE;")
con.execute("INSERT INTO sales (receipt_no, cashier_id, subtotal_cents, discount_total_cents, "
            "tax_total_cents, grand_total_cents, tender_type, tendered_amount_cents, change_due_cents, status) "
            "VALUES ('RCP-TEST-000002', 1, 300, 0, 45, 345, 'CARD', 0, 0, 'COMPLETED')")
con.execute("INSERT INTO sale_items (sale_id, product_id, sku, quantity, unit_price_cents, "
            "unit_cost_cents, tax_rate_bps, discount_cents, line_total_cents) "
            "VALUES (2, ?, 'SKU-001', 1, 300, 150, 1500, 0, 300)", (p1[0],))
con.execute("UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand - 1 WHERE product_id=?", (p1[0],))
con.execute("UPDATE inventory_balances SET quantity_on_hand = 3 WHERE product_id = ?", (prods["SKU-003"][0],))
con.execute("COMMIT;")

sale_date = con.execute("SELECT date(created_at) FROM sales WHERE id=2").fetchone()[0]
con.close()

# --- run the hermes tools read-only against the test db
os.environ["POS_DB_PATH"] = DB
sys.path.insert(0, os.path.join(ROOT, "hermes_tools"))
import pos_hermes_tools as tools  # noqa: E402

summary = json.loads(tools.get_daily_sales_summary(sale_date))
low = json.loads(tools.get_low_stock_report())
forecast = json.loads(tools.get_inventory_velocity_forecast(days=14))

assert summary["transaction_count"] == 1, summary          # voided sale excluded
assert summary["gross_sales_cents"] == 345, summary
assert summary["by_tender"] == [{"tender_type": "CARD", "count": 1, "total_cents": 345}], summary
assert low["count"] == 1 and low["items"][0]["sku"] == "SKU-003", low
fc = {i["sku"]: i for i in forecast["items"]}
assert fc["SKU-001"]["units_sold_last_days"] == 1 and fc["SKU-001"]["quantity_on_hand"] == 99, fc["SKU-001"]

print("schema: applied OK, WAL mode =", "wal")
print("record_sale math: subtotal=750 discount=50 tax=91 grand=791 change=1209  OK")
print("stock after sale: SKU-001=98 SKU-002=99  OK; after void: 100/100  OK")
print("sync_queue rows:", sqlite3.connect(f"file:{DB}?mode=ro", uri=True)
      .execute("SELECT COUNT(*) FROM sync_queue").fetchone()[0])
print("daily summary:", json.dumps(summary))
print("low stock:", json.dumps(low))
print("forecast SKU-001:", json.dumps(fc["SKU-001"]))
print("ALL CHECKS PASSED")
