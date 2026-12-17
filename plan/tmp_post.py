import os, sqlite3
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
con = sqlite3.connect('file:' + db.replace('\\', '/') + '?mode=ro', uri=True)
con.row_factory = sqlite3.Row
print('== POST-FIX surfaces (read-only) ==')
print('-- products (worked example + key rows) --')
for r in con.execute("select sku,cost_price_cents,selling_price_cents,tax_rate_bps,"
                     "quantity_on_hand from products p left join inventory_balances ib"
                     " on ib.product_id=p.id where sku in"
                     " ('BULB-SW-B22','CABLE-15TE','CABLE-15-ROLL','TAPE-BIG','BAT-AAA',"
                     "'DP-63A','AVS-3PH','FLOOD-200W') order by sku"):
    print('  %-14s cost=%-9d sell=%-9d bps=%-5d qty=%s'
          % (r['sku'], r['cost_price_cents'], r['selling_price_cents'],
             r['tax_rate_bps'], r['quantity_on_hand']))
print('-- sales --')
for r in con.execute("select id,subtotal_cents,discount_total_cents,tax_total_cents,"
                     "grand_total_cents from sales order by id"):
    print('  sale%d sub=%d disc=%d tax=%d grand=%d'
          % (r['id'], r['subtotal_cents'], r['discount_total_cents'],
             r['tax_total_cents'], r['grand_total_cents']))
print('-- payments --')
for r in con.execute("select id,amount_cents,method,reference_type from payments order by id"):
    print('  pay%d amount=%d %s (%s)' % (r['id'], r['amount_cents'], r['method'], r['reference_type']))
print('-- due_reminders --')
for r in con.execute("select id,total_amount_cents,balance_due_cents,status from due_reminders order by id"):
    print('  rem%d total=%d bal=%d %s' % (r['id'], r['total_amount_cents'], r['balance_due_cents'], r['status']))
r = con.execute("select credit_limit_cents from customers order by id limit 1").fetchone()
print('-- customer credit_limit = %d --' % r['credit_limit_cents'])
print('-- sync_queue money payloads (sample: product + sale) --')
import json
r = con.execute("select payload_json from sync_queue where entity_type='product' "
                "and payload_json like '%BULB-SW-B22%' limit 1").fetchone()
if r:
    p = json.loads(r['payload_json'])
    print('  product BULB-SW-B22 cost=%s sell=%s' % (p.get('cost_price_cents'), p.get('selling_price_cents')))
r = con.execute("select payload_json from sync_queue where entity_type='sale' order by id limit 1").fetchone()
if r:
    p = json.loads(r['payload_json'])
    ln = p['lines'][0] if p.get('lines') else {}
    print('  sale1 sub=%s tax=%s grand=%s | line0 unit_price=%s unit_cost=%s line_total=%s'
          % (p.get('subtotal'), p.get('tax_total'), p.get('grand_total'),
             ln.get('unit_price'), ln.get('unit_cost'), ln.get('line_total')))
print('-- out-of-scope (must be UNCHANGED) --')
r = con.execute("select total_cents from purchase_orders order by id limit 1").fetchone()
print('  purchase_orders.total_cents = %s (expect 10, untouched)' % (r['total_cents'] if r else None))
r = con.execute("select count(*) from audit_logs").fetchone()
print('  audit_logs rows = %d (untouched)' % r[0])
con.close()
