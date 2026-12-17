import os, sqlite3
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
uri = 'file:' + db.replace('\\', '/') + '?mode=ro'
con = sqlite3.connect(uri, uri=True)
con.row_factory = sqlite3.Row
cur = con.cursor()
tables = [r[0] for r in cur.execute(
    "select name from sqlite_master where type='table' and name not like 'sqlite_%' order by name")]
print('TABLES:', tables)
print()
for t in tables:
    cols = [(r[1], r[2]) for r in cur.execute('pragma table_info(%s)' % t)]
    n = cur.execute('select count(*) from %s' % t).fetchone()[0]
    print('%-22s rows=%-6s' % (t, n))
    for name, typ in cols:
        print('    %-22s %s' % (name, typ))
con.close()
