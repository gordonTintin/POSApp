# Stage 26.4 blast-radius enumeration - READ ONLY (file:...?mode=ro)
# Enumerates every money column in every table, dumps the small money tables
# in full, samples sync_queue payloads, and computes the correction aggregates.
import os, sqlite3, json

db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
uri = 'file:' + db.replace('\\', '/') + '?mode=ro'
con = sqlite3.connect(uri, uri=True)
con.row_factory = sqlite3.Row

MONEY_HINTS = ('cents', 'amount', 'price', 'cost', 'total', 'limit', 'balance', 'value', 'tender', 'change')

def is_money(col):
    c = col.lower()
    return any(h in c for h in MONEY_HINTS)

tables = [r[0] for r in con.execute("select name from sqlite_master where type='table' order by name")]

print('=' * 78)
print('SCHEMA: money-ish columns per table (column :: type)')
print('=' * 78)
for t in tables:
    cols = con.execute(f'pragma table_info({t})').fetchall()
    money = [(c['name'], c['type']) for c in cols if is_money(c['name'])]
    n = con.execute(f'select count(*) from {t}').fetchone()[0]
    if money:
        print(f'\n[{t}]  rows={n}')
        for name, typ in money:
            print(f'    {name} :: {typ}')
    else:
        print(f'\n[{t}]  rows={n}   (no money-looking columns)')

print()
print('=' * 78)
print('FULL DUMP of small money tables')
print('=' * 78)
def dump(t, order='id'):
    rows = con.execute(f'select * from {t} order by {order}').fetchall()
    print(f'\n--- {t} ({len(rows)} rows) ---')
    if not rows:
        print('   (empty)')
        return
    cols = rows[0].keys()
    print('   ' + ' | '.join(cols))
    for r in rows:
        print('   ' + ' | '.join(str(r[c]) for c in cols))

for t in ['sale_items', 'sales', 'payments', 'customers', 'customer_ledger',
          'due_reminders', 'expenses', 'supplier_bills', 'purchase_orders',
          'purchase_order_lines', 'stock_transfers', 'reversals']:
    dump(t)

print()
print('=' * 78)
print('stock_movements: columns + distinct movement_type + money check')
print('=' * 78)
sm_cols = [c['name'] for c in con.execute('pragma table_info(stock_movements)')]
print('   columns:', sm_cols)
print('   money-ish:', [c for c in sm_cols if is_money(c)])
for r in con.execute('select movement_type, count(*), sum(delta_quantity) from stock_movements group by movement_type'):
    print(f'   {r[0]}: n={r[1]} sum_delta={r[2]}')

print()
print('=' * 78)
print('audit_logs: columns + sample (money in JSON details?)')
print('=' * 78)
al_cols = [c['name'] for c in con.execute('pragma table_info(audit_logs)')]
print('   columns:', al_cols)
for r in con.execute('select * from audit_logs order by id limit 3'):
    print('   ', dict(r))

print()
print('=' * 78)
print('sync_queue: columns + count + sample payloads (raw)')
print('=' * 78)
sq_cols = [c['name'] for c in con.execute('pragma table_info(sync_queue)')]
print('   columns:', sq_cols)
n = con.execute('select count(*) from sync_queue').fetchone()[0]
print('   count:', n)
# group by entity_type / operation if present
for colname in sq_cols:
    if 'type' in colname.lower() or 'operation' in colname.lower() or 'entity' in colname.lower() or 'table' in colname.lower():
        try:
            rows = con.execute(f'select {colname}, count(*) from sync_queue group by {colname}').fetchall()
            print(f'   by {colname}:', [(r[0], r[1]) for r in rows])
        except Exception as e:
            pass
print('   --- first 6 rows (full) ---')
for r in con.execute('select * from sync_queue order by id limit 6'):
    print('   ', dict(r))

print()
print('=' * 78)
print('CORRECTION AGGREGATES (raw as stored)')
print('=' * 78)
q = lambda s: con.execute(s).fetchone()[0]
print('   products: total/active/inactive =',
      q('select count(*) from products'),
      q('select count(*) from products where is_active=1'),
      q('select count(*) from products where is_active=0'))
print('   SUM(cost_price_cents) all products      =', q('select sum(cost_price_cents) from products'))
print('   SUM(selling_price_cents) all products   =', q('select sum(selling_price_cents) from products'))
print('   SUM(qty*cost) join balances (corrected?)=',
      q('select sum(b.quantity_on_hand * p.cost_price_cents) from inventory_balances b join products p on p.id=b.product_id'))
print('   SUM(qty*sell) join balances             =',
      q('select sum(b.quantity_on_hand * p.selling_price_cents) from inventory_balances b join products p on p.id=b.product_id'))
print('   sale_items: n =', q('select count(*) from sale_items'))
print('   sales: n =', q('select count(*) from sales'))
print('   payments: n =', q('select count(*) from payments'))
print('   sales totals: SUM(subtotal)=%s SUM(tax)=%s SUM(grand)=%s' % (
      q('select sum(subtotal_cents) from sales'),
      q('select sum(tax_total_cents) from sales'),
      q('select sum(grand_total_cents) from sales')))
print('   payments SUM(amount_cents) =', q('select sum(amount_cents) from payments'))
con.close()
