import os, sqlite3
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
con = sqlite3.connect('file:' + db.replace('\\','/') + '?mode=ro', uri=True)
con.row_factory = sqlite3.Row
print('== app_settings ==')
for r in con.execute('select key, value from app_settings order by key'):
    print('  %-22s = %s' % (r['key'], r['value']))
print()
print('== payments ==')
for r in con.execute('select * from payments order by id'):
    print(dict(r))
con.close()
