import sqlite3, os
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
con = sqlite3.connect('file:' + db.replace('\\','/') + '?mode=ro', uri=True)
con.row_factory = sqlite3.Row
print('== suppliers ==')
for r in con.execute('select id, name, balance_due_cents from suppliers order by id'):
    print(' ', dict(r))
print('== demo products (SKU-00x) ==')
for r in con.execute("select id, sku, name, cost_price_cents, selling_price_cents, tax_rate_bps, is_active from products where sku like 'SKU-00%' order by sku"):
    print(' ', dict(r))
print('== audit_logs: do product/sale/payment/... details carry money keys? ==')
rows = list(con.execute("select action_type, entity_type, details_json from audit_logs where entity_type in ('product','sale','payment','due_reminder','customer','supplier','purchase_order') order by id"))
money_keys = ('_cents', 'price', 'amount', 'total', 'balance', 'credit_limit')
hits = 0
for r in rows:
    d = r['details_json'] or ''
    if any(k in d for k in money_keys):
        hits += 1
        if hits <= 6:
            print('  MONEY', r['action_type'], r['entity_type'], d[:160])
print('  total rows of those entity types:', len(rows), '| rows whose details mention a money key:', hits)
print('== distinct audit action_type x entity_type ==')
for r in con.execute("select action_type, entity_type, count(*) c from audit_logs group by action_type, entity_type order by c desc"):
    print('  ', r['action_type'], r['entity_type'], r['c'])
con.close()
