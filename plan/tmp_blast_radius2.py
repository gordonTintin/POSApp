# Stage 26.4 blast-radius part 2 - READ ONLY. sync_queue payloads, audit_logs,
# aggregates, stock_movements reasons, and the timeline of every money row.
import os, sqlite3, json

db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
uri = 'file:' + db.replace('\\', '/') + '?mode=ro'
con = sqlite3.connect(uri, uri=True)
con.row_factory = sqlite3.Row

print('=' * 78)
print('sync_queue: full schema')
print('=' * 78)
for c in con.execute('pragma table_info(sync_queue)'):
    print(f'   {c["name"]} :: {c["type"]}')
n = con.execute('select count(*) from sync_queue').fetchone()[0]
print('   count:', n)
# distribution by entity_type / operation / status
for col in ('entity_type', 'operation', 'status', 'synced'):
    try:
        rows = con.execute(f'select {col}, count(*) from sync_queue group by {col}').fetchall()
        print(f'   by {col}:', [(r[0], r[1]) for r in rows])
    except Exception:
        pass
print('   --- first 4 rows (full) ---')
for r in con.execute('select * from sync_queue order by id limit 4'):
    d = dict(r)
    # truncate payload for readability
    if 'payload_json' in d and d['payload_json']:
        p = d['payload_json']
        d['payload_json'] = p[:300] + ('...' if len(p) > 300 else '')
    print('   ', d)
print('   --- any payload containing money keys? sample 3 with cents/price/total ---')
cnt = 0
for r in con.execute('select * from sync_queue order by id'):
    p = r['payload_json'] if 'payload_json' in r.keys() else None
    if p and any(k in p for k in ('cents', 'price', 'total', 'amount', 'cost')):
        print('    id=%s entity=%s op=%s' % (r['id'], r['entity_type'] if 'entity_type' in r.keys() else '?', r['operation'] if 'operation' in r.keys() else '?'))
        print('      payload:', p[:400])
        cnt += 1
        if cnt >= 3:
            break
if cnt == 0:
    print('      (no payload contained money-looking keys)')

print()
print('=' * 78)
print('audit_logs: schema + 3 samples (money in details?)')
print('=' * 78)
for c in con.execute('pragma table_info(audit_logs)'):
    print(f'   {c["name"]} :: {c["type"]}')
for r in con.execute('select * from audit_logs order by id limit 3'):
    print('   ', dict(r))
# does any audit detail mention cents/price?
try:
    m = con.execute("select count(*) from audit_logs where details like '%cents%' or details like '%price%' or details like '%total%'").fetchone()[0]
    print('   audit_logs rows whose details mention cents/price/total:', m)
except Exception as e:
    print('   (details col query failed:', e, ')')

print()
print('=' * 78)
print('stock_movements: reason distribution + date range')
print('=' * 78)
for r in con.execute('select reason, count(*), sum(delta) from stock_movements group by reason order by reason'):
    print(f'   {r[0]}: n={r[1]} sum_delta={r[2]}')
print('   date range:', con.execute('select min(created_at), max(created_at) from stock_movements').fetchone()[:])

print()
print('=' * 78)
print('TIMELINE: created_at ranges per money table (vs 26.2 build)')
print('=' * 78)
for t, col in [('sales','created_at'), ('payments','created_at'), ('due_reminders','created_at'),
               ('customers','created_at'), ('purchase_orders','created_at'), ('audit_logs','created_at'),
               ('sync_queue','created_at')]:
    try:
        r = con.execute(f'select min({col}), max({col}), count(*) from {t}').fetchone()
        print(f'   {t}: min={r[0]} max={r[1]} n={r[2]}')
    except Exception as e:
        print(f'   {t}: (err {e})')

print()
print('=' * 78)
print('CORRECTION AGGREGATES (raw as stored)')
print('=' * 78)
q = lambda s: con.execute(s).fetchone()[0]
print('   products total/active/inactive =',
      q('select count(*) from products'),
      q('select count(*) from products where is_active=1'),
      q('select count(*) from products where is_active=0'))
print('   SUM(cost_price_cents) all      =', q('select sum(cost_price_cents) from products'))
print('   SUM(selling_price_cents) all   =', q('select sum(selling_price_cents) from products'))
print('   SUM(qty*cost) join balances    =',
      q('select sum(b.quantity_on_hand * p.cost_price_cents) from inventory_balances b join products p on p.id=b.product_id'))
print('   SUM(qty*sell) join balances    =',
      q('select sum(b.quantity_on_hand * p.selling_price_cents) from inventory_balances b join products p on p.id=b.product_id'))
print('   sale_items n =', q('select count(*) from sale_items'),
      ' SUM(line_total) =', q('select sum(line_total_cents) from sale_items'))
print('   sales n =', q('select count(*) from sales'),
      ' SUM(subtotal)=%s SUM(tax)=%s SUM(grand)=%s SUM(tendered)=%s SUM(change)=%s' % (
      q('select sum(subtotal_cents) from sales'), q('select sum(tax_total_cents) from sales'),
      q('select sum(grand_total_cents) from sales'), q('select sum(tendered_amount_cents) from sales'),
      q('select sum(change_due_cents) from sales')))
print('   payments n =', q('select count(*) from payments'), ' SUM(amount) =', q('select sum(amount_cents) from payments'))
print('   due_reminders SUM(total)=%s SUM(balance)=%s' % (
      q('select sum(total_amount_cents) from due_reminders'), q('select sum(balance_due_cents) from due_reminders')))
print('   customers SUM(credit_limit) =', q('select sum(credit_limit_cents) from customers'))
print('   purchase_orders SUM(total) =', q('select sum(total_cents) from purchase_orders'),
      ' po_lines SUM(unit_cost*qty) =', q('select sum(unit_cost_cents*quantity) from purchase_order_lines'))
con.close()
