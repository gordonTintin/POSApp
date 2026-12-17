import os, sqlite3, json
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
con = sqlite3.connect('file:' + db.replace('\\','/') + '?mode=ro', uri=True)
con.row_factory = sqlite3.Row

print('== suppliers (balance_due_cents) ==')
for r in con.execute('select id, name, balance_due_cents from suppliers order by id'):
    print('  id=%s name=%r balance_due_cents=%s' % (r['id'], r['name'], r['balance_due_cents']))

print('\n== demo products SKU-00x ==')
for r in con.execute("select id, sku, name, cost_price_cents, selling_price_cents, tax_rate_bps, is_active from products where sku like 'SKU-00%' order by sku"):
    print('  id=%s %s %r cost=%s sell=%s bps=%s active=%s' % (r['id'], r['sku'], r['name'], r['cost_price_cents'], r['selling_price_cents'], r['tax_rate_bps'], r['is_active']))

print('\n== sync_queue: one sample payload per money-bearing entity_type ==')
for et in ['product','sale','payment','due_reminder','customer','supplier','purchase_order']:
    row = con.execute('select id, entity_type, operation, entity_key, payload_json from sync_queue where entity_type=? order by id limit 1', (et,)).fetchone()
    if row:
        print('  --- %s (sq id=%s op=%s key=%s) ---' % (et, row['id'], row['operation'], row['entity_key']))
        try:
            p = json.loads(row['payload_json'])
            print('     keys:', sorted(p.keys()))
            # show any *_cents keys and their values
            money = {k:v for k,v in p.items() if 'cents' in k.lower() or 'total' in k.lower() or 'amount' in k.lower() or 'price' in k.lower() or 'limit' in k.lower() or 'balance' in k.lower()}
            print('     money-ish:', money)
        except Exception as e:
            print('     (parse err)', e, row['payload_json'][:200])

print('\n== sync_queue money-bearing payload COUNT by entity_type ==')
for r in con.execute("select entity_type, count(*) n from sync_queue where payload_json like '%_cents%' or payload_json like '%amount%' or payload_json like '%price%' or payload_json like '%total%' group by entity_type order by n desc"):
    print('  %-16s %s' % (r['entity_type'], r['n']))

print('\n== audit_logs: action_type distribution + non-login details samples ==')
for r in con.execute('select action_type, count(*) n from audit_logs group by action_type order by n desc'):
    print('  %-22s %s' % (r['action_type'], r['n']))
print('  --- sample details_json for non-login actions ---')
for r in con.execute("select action_type, entity_type, details_json from audit_logs where action_type not like '%LOGIN%' group by action_type limit 12"):
    print('  [%s/%s] %s' % (r['action_type'], r['entity_type'], (r['details_json'] or '')[:160]))

print('\n== audit_logs details_json money-key check ==')
n = con.execute("select count(*) from audit_logs where details_json like '%_cents%' or details_json like '%amount%' or details_json like '%price%'").fetchone()[0]
print('  rows whose details_json contains money-ish keys:', n)

con.close()
