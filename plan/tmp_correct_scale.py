#!/usr/bin/env python3
# Stage 26.4 — 100x price-scale DATA CORRECTION (production DB).
# Whole-KSh values were bound verbatim into *_cents columns at catalog load;
# the Currency.h formatter divides by 100, so every money surface renders 100x too small.
# This rescales the wrong-scale rows to true minor units (x100). READ ground truth first.
#
#   dry-run (default):  python tmp_correct_scale.py
#   apply:              python tmp_correct_scale.py --apply
#
# SCOPE (decided in 26.3/26.4 investigation):
#   IN  (wrong-scale, x100): products, sale_items, sales, payments, due_reminders,
#       customers, suppliers(all 0 -> no-op), and the 63 sync_queue money payloads
#       (purchase_order payload SKIPPED - test artifact).
#   OUT (do NOT touch):      purchase_orders / purchase_order_lines (value 10, not
#       catalog-derived -> test/placeholder), audit_logs (immutable forensic action
#       log; left as-is + noted in report), inventory_balances/stock_movements
#       (quantities, no money), categories/users/settings/stock_transfers.
import os, sys, sqlite3, json, time

APPLY = '--apply' in sys.argv
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')

# table -> money columns (every row in these tables is wrong-scale; x100 all)
TABLE_COLS = {
    'products':      ['cost_price_cents', 'selling_price_cents'],
    'sale_items':    ['unit_price_cents', 'unit_cost_cents', 'discount_cents', 'line_total_cents'],
    'sales':         ['subtotal_cents', 'discount_total_cents', 'tax_total_cents',
                      'grand_total_cents', 'tendered_amount_cents', 'change_due_cents'],
    'payments':      ['amount_cents'],
    'due_reminders': ['total_amount_cents', 'balance_due_cents'],
    'customers':     ['credit_limit_cents'],
    'suppliers':     ['balance_due_cents'],
}
# sync_queue payload money keys per entity_type (top-level). purchase_order SKIPPED.
SQ_MONEY = {
    'product':      ['cost_price_cents', 'selling_price_cents'],
    'sale':         ['subtotal', 'discount_total', 'tax_total', 'grand_total',
                     'tendered_amount', 'change_due'],
    'payment':      ['amount_cents'],
    'due_reminder': ['total_amount_cents', 'balance_due_cents'],
    'customer':     ['credit_limit_cents'],
    'supplier':     ['balance_due_cents'],
}
# sale.lines[] money keys - defensive set; dry-run prints the real keys to confirm.
SALE_LINE_MONEY = ['unit_price', 'unit_cost', 'line_total', 'discount',
                   'unit_price_cents', 'unit_cost_cents', 'line_total_cents', 'discount_cents']

def one(con, sql, args=()):
    return con.execute(sql, args).fetchone()[0]

def sum_qty_cost(con):
    return one(con, 'select coalesce(sum(ib.quantity_on_hand*p.cost_price_cents),0) '
                    'from inventory_balances ib join products p on p.id=ib.product_id')

def counts(con):
    return {t: one(con, 'select count(*) from ' + t) for t in TABLE_COLS}

# ---- backup (apply only) via sqlite3 backup API (WAL-consistent) ----
if APPLY:
    stamp = time.strftime('%Y%m%d-%H%M%S')
    bak = os.path.join(os.path.dirname(db), 'pos_data.db.bak-' + stamp)
    _s = sqlite3.connect(db); _d = sqlite3.connect(bak)
    _s.backup(_d); _d.close(); _s.close()
    _b = sqlite3.connect(bak)
    print('BACKUP  :', bak)
    print('BACKUP schema_version =', one(_b, "select value from app_settings where key='schema_version'"))
    _b.close()

con = sqlite3.connect(db) if APPLY else sqlite3.connect(
    'file:' + db.replace('\\', '/') + '?mode=ro', uri=True)

before_counts = counts(con)
before_sqc = sum_qty_cost(con)
print('\nBEFORE counts   :', before_counts)
print('BEFORE SUM(qty*cost) =', before_sqc)

# ---- print sale payload structure (confirms sale.lines money keys) ----
sale = con.execute("select payload_json from sync_queue where entity_type='sale' "
                   'order by id limit 1').fetchone()
if sale:
    p = json.loads(sale[0])
    print('\nSALE payload top keys :', sorted(p.keys()))
    lines = p.get('lines')
    if isinstance(lines, list) and lines:
        print('SALE lines[0] keys    :', sorted(lines[0].keys()))
        print('SALE lines[0] values  :', json.dumps(lines[0]))
    else:
        print('SALE lines: (empty/absent)')

if not APPLY:
    print('\nDRY RUN — nothing written. Inspect SALE lines keys above, then re-run with --apply.')
    con.close(); sys.exit(0)

# ---- apply: single transaction ----
con.isolation_level = None
con.execute('BEGIN IMMEDIATE')
ok = True
try:
    print('\n-- money tables x100 --')
    for t, cols in TABLE_COLS.items():
        for c in cols:
            cur = con.execute('update ' + t + ' set ' + c + ' = ' + c + ' * 100')
            print('  %-16s %-22s rows=%d' % (t, c, cur.rowcount))

    print('-- sync_queue money payloads x100 --')
    sq = 0
    for et, keys in SQ_MONEY.items():
        rows = con.execute('select id, payload_json from sync_queue where entity_type=?',
                           (et,)).fetchall()
        for rid, pj in rows:
            p = json.loads(pj); ch = False
            for k in keys:
                if isinstance(p.get(k), (int, float)) and not isinstance(p.get(k), bool):
                    p[k] = p[k] * 100; ch = True
            if et == 'sale' and isinstance(p.get('lines'), list):
                for line in p['lines']:
                    for k in SALE_LINE_MONEY:
                        if isinstance(line.get(k), (int, float)) and not isinstance(line.get(k), bool):
                            line[k] = line[k] * 100; ch = True
            if ch:
                con.execute('update sync_queue set payload_json=? where id=?',
                            (json.dumps(p), rid)); sq += 1
        print('  %-14s payloads=%d' % (et, len(rows)))
    print('  sync_queue payloads rewritten:', sq)

    # ---- pre-COMMIT guards ----
    after_counts = counts(con)
    after_sqc = sum_qty_cost(con)
    fk = con.execute('pragma foreign_key_check').fetchall()
    print('\nGUARD counts   :', 'OK' if after_counts == before_counts else 'FAIL %s' % after_counts)
    print('GUARD fk_check :', 'OK (empty)' if not fk else 'FAIL %s' % fk[:5])
    print('GUARD sum(qty*cost): before=%d after=%d expect=%d -> %s'
          % (before_sqc, after_sqc, before_sqc * 100,
             'OK' if after_sqc == before_sqc * 100 else 'FAIL'))
    if after_counts != before_counts: ok = False
    if fk: ok = False
    if after_sqc != before_sqc * 100: ok = False

    if ok:
        con.execute('COMMIT'); print('\nCOMMITTED.')
    else:
        con.execute('ROLLBACK'); print('\nROLLED BACK — a guard failed.')
except Exception as e:
    try: con.execute('ROLLBACK')
    except Exception: pass
    print('\nERROR (rolled back):', repr(e))
finally:
    con.close()
