import os, sqlite3, json
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
con = sqlite3.connect('file:' + db.replace('\\','/') + '?mode=ro', uri=True)
con.row_factory = sqlite3.Row
print('== FULL sale payload_json (both rows) ==')
for r in con.execute("select id, entity_key, payload_json from sync_queue where entity_type='sale' order by id"):
    print('--- sq id=%s key=%s ---' % (r['id'], r['entity_key']))
    print(json.dumps(json.loads(r['payload_json']), indent=1))
print('\n== audit_logs rows whose details_json carries money (full) ==')
for r in con.execute("select id, action_type, entity_type, details_json from audit_logs where details_json like '%_cents%' or details_json like '%amount%' or details_json like '%price%' or details_json like '%total%' order by id"):
    print('  [%s/%s] %s' % (r['action_type'], r['entity_type'], r['details_json']))
con.close()
