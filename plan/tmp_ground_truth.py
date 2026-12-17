"""Stage 26.3 - read-only ground-truth dump of the production DB (v2, correct schema)."""
import os, sqlite3
from datetime import datetime, timezone

db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
uri = 'file:' + db.replace('\\', '/') + '?mode=ro'
con = sqlite3.connect(uri, uri=True)
con.row_factory = sqlite3.Row
cur = con.cursor()

out = []
def p(*a):
    out.append(' '.join(str(x) for x in a))

p('# Inventory ground truth - Stage 26.3 read-and-report')
p('# Source: pos_data.db at %LOCALAPPDATA%\\POSApp\\ (opened READ-ONLY: file:...?mode=ro)')
p('# Dumped: %s' % datetime.now(timezone.utc).strftime('%Y-%m-%d %H:%M:%S UTC'))
p('# DB size: %d bytes' % os.path.getsize(db))
p('#')
p('# UNITS: cost_price_cents / selling_price_cents / *_total_cents = CENTS (divide by 100 for KSh).')
p('#         tax_rate_bps = basis points (1600 = 16%).')
p('# Quantity lives in inventory_balances (per location), NOT in products.')
p()

p('## products: row count')
p('total: %d   active: %d   inactive: %d' % (
    cur.execute('select count(*) from products').fetchone()[0],
    cur.execute('select count(*) from products where is_active=1').fetchone()[0],
    cur.execute('select count(*) from products where is_active=0').fetchone()[0]))
p()

q = """
select p.id, p.sku, p.name, p.cost_price_cents, p.selling_price_cents,
       p.tax_rate_bps, p.unit_type, p.is_active, p.category,
       coalesce(b.quantity_on_hand,0) as qty
from products p
left join inventory_balances b on b.product_id = p.id
order by p.sku
"""
rows = cur.execute(q).fetchall()

hdr = '%-4s %-12s %-32s %-10s %-10s %-10s %-8s %-6s %-3s %-6s %s' % (
    'id','sku','name','cost_c','sell_c','margin_c','tax_bps','unit','act','qty','flags')
p('## Full dump, raw cents (ordered by sku)')
p(hdr)
p('-'*len(hdr))
m0 = []; cg = []
for r in rows:
    cost, sell = r['cost_price_cents'], r['selling_price_cents']
    margin = (sell - cost) if (cost is not None and sell is not None) else None
    flags = []
    if margin is None:
        flags.append('NULL-PRICE')
    else:
        if margin <= 0:
            flags.append('MARGIN<=0')
            m0.append(r)
        if cost > sell:
            flags.append('COST>SELL')
            cg.append(r)
    if margin is not None and sell and margin > sell:
        flags.append('ABSURD-MARGIN')
    p('%-4s %-12s %-32s %-10s %-10s %-10s %-8s %-6s %-3s %-6s %s' % (
        r['id'], r['sku'] or '', (r['name'] or '')[:32], cost, sell, margin,
        r['tax_rate_bps'], (r['unit_type'] or '')[:6], r['is_active'], r['qty'],
        ' '.join(flags)))
p()

p('## Flagged rows')
p('margin <= 0: %d rows' % len(m0))
for r in m0:
    p('  id=%s %s cost=%s sell=%s qty=%s' % (r['id'], r['sku'], r['cost_price_cents'], r['selling_price_cents'], r['qty']))
p('cost > selling: %d rows' % len(cg))
for r in cg:
    p('  id=%s %s cost=%s sell=%s' % (r['id'], r['sku'], r['cost_price_cents'], r['selling_price_cents']))
p()

p('## Tax-rate distribution')
for r in cur.execute('select tax_rate_bps, count(*) from products group by tax_rate_bps order by tax_rate_bps'):
    p('  tax_bps=%-6s rows=%d' % (r[0], r[1]))
p()

p('## Zero-rated rows (tax_bps = 0 or NULL)')
for r in cur.execute("""select p.sku, p.name, p.cost_price_cents, p.selling_price_cents,
                                coalesce(b.quantity_on_hand,0) qty
                         from products p left join inventory_balances b on b.product_id=p.id
                         where coalesce(p.tax_rate_bps,0)=0 order by p.sku"""):
    p('  %-12s cost=%-8s sell=%-8s qty=%-4s %s' % (r[0], r[2], r[3], r[4], r[1]))
p()

p('## _per_m SKUs (metered)')
for r in cur.execute("""select sku, name, cost_price_cents, selling_price_cents, tax_rate_bps,
                                coalesce(b.quantity_on_hand,0) qty, unit_type
                         from products p left join inventory_balances b on b.product_id=p.id
                         where sku like '%%_per_m%%' order by sku"""):
    p('  %-14s cost=%-8s sell=%-8s tax_bps=%-6s qty=%-4s unit=%s  %s' % (
        r[0], r[2], r[3], r[4], r[5], r[6], r[1]))
p()

p('## Rows with quantity > 0 (catalog of 50?) vs zero-qty extras')
n50 = cur.execute("""select count(*) from products p left join inventory_balances b on b.product_id=p.id
                     where coalesce(b.quantity_on_hand,0) > 0""").fetchone()[0]
p('products with qty>0: %d' % n50)
p('products with qty=0 / no balance row:')
for r in cur.execute("""select p.id, p.sku, p.name, p.is_active, p.cost_price_cents, p.selling_price_cents
                        from products p left join inventory_balances b on b.product_id=p.id
                        where coalesce(b.quantity_on_hand,0)=0 order by p.sku"""):
    p('  id=%s %-12s active=%s cost=%s sell=%s  %s' % (r[0], r[1], r[3], r[4], r[5], r[2]))
p()

p('## Load-assertion cross-check (catalog-normalization: 50 products, qty x cost = 352,405)')
tot = cur.execute('select coalesce(sum(b.quantity_on_hand * p.cost_price_cents),0) from products p join inventory_balances b on b.product_id=p.id').fetchone()[0]
tot_all = cur.execute('select coalesce(sum(b.quantity_on_hand * p.cost_price_cents),0) from products p left join inventory_balances b on b.product_id=p.id').fetchone()[0]
p('sum(qty x cost_cents) over balance rows = %s   (join only)  /  %s (left join)' % (tot, tot_all))
p('NOTE: current balances reflect post-sale stock movements, so this is NOT expected to still equal 352405.')
p()

p('## Worked-example rows of interest')
for sku in ('DP-63A','TAPE-BIG','BAT-AAA'):
    r = cur.execute("""select sku,name,cost_price_cents,selling_price_cents,tax_rate_bps,
                              coalesce(b.quantity_on_hand,0) qty, is_active
                       from products p left join inventory_balances b on b.product_id=p.id where sku=?""", (sku,)).fetchone()
    if r:
        p('  %-10s cost=%-6s sell=%-6s tax_bps=%-5s qty=%-4s active=%s  %s' % (
            r[0], r[2], r[3], r[4], r[5], r[6], r[1]))
    else:
        p('  %-10s -> NOT FOUND' % sku)
r = cur.execute("""select p.sku,p.name,p.cost_price_cents,p.selling_price_cents,p.tax_rate_bps,
                          coalesce(b.quantity_on_hand,0) qty
                   from products p left join inventory_balances b on b.product_id=p.id
                   where p.name like '%%B22%%' or p.name like '%%Tronic%%'""").fetchall()
for x in r:
    p('  %-10s cost=%-6s sell=%-6s tax_bps=%-5s qty=%-4s  %s' % (x[0], x[2], x[3], x[4], x[5], x[1]))
p()

p('## NULL / zero price sanity')
p('cost_price_cents IS NULL:      %d' % cur.execute('select count(*) from products where cost_price_cents is null').fetchone()[0])
p('selling_price_cents IS NULL:   %d' % cur.execute('select count(*) from products where selling_price_cents is null').fetchone()[0])
p('cost_price_cents = 0:          %d' % cur.execute('select count(*) from products where cost_price_cents=0').fetchone()[0])
p('selling_price_cents = 0:       %d' % cur.execute('select count(*) from products where selling_price_cents=0').fetchone()[0])
p('tax_rate_bps IS NULL:          %d' % cur.execute('select count(*) from products where tax_rate_bps is null').fetchone()[0])
p()

p('## Sales (production till activity) - unit price vs cost vs product row')
for s in cur.execute('select * from sales order by id'):
    p('sale id=%s receipt=%s created=%s subtotal=%s discount=%s tax=%s grand=%s status=%s' % (
        s['id'], s['receipt_no'], s['created_at'], s['subtotal_cents'],
        s['discount_total_cents'], s['tax_total_cents'], s['grand_total_cents'], s['status']))
    for it in cur.execute('select * from sale_items where sale_id=? order by id', (s['id'],)):
        pr = cur.execute('select name, selling_price_cents, cost_price_cents, tax_rate_bps from products where id=?', (it['product_id'],)).fetchone()
        exp_unit = pr['selling_price_cents'] if pr else None
        agree = 'AGREE' if (exp_unit is not None and it['unit_price_cents'] == exp_unit) else '*** DIFFERS ***'
        p('  item: sku=%s qty=%s unit_price=%s unit_cost=%s tax_bps=%s disc=%s line_total=%s' % (
            it['sku'], it['quantity'], it['unit_price_cents'], it['unit_cost_cents'],
            it['tax_rate_bps'], it['discount_cents'], it['line_total_cents']))
        p('       product row: name=%s sell=%s cost=%s tax_bps=%s  -> unit_price vs sell: %s' % (
            pr['name'] if pr else '?', exp_unit, pr['cost_price_cents'] if pr else '?',
            pr['tax_rate_bps'] if pr else '?', agree))
        if exp_unit is not None and pr['cost_price_cents'] is not None:
            tax_on_sell = it['line_total_cents'] * it['tax_rate_bps'] // 10000
            tax_on_cost = (it['quantity'] * pr['cost_price_cents']) * it['tax_rate_bps'] // 10000
            p('       tax arithmetic: line_total x bps/10000 on SELL = %s ; on COST = %s' % (tax_on_sell, tax_on_cost))
p()

con.close()
dest = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'inventory-ground-truth.txt')
with open(dest, 'w', newline='\n') as f:
    f.write('\n'.join(out) + '\n')
print('WROTE %s (%d lines)' % (dest, len(out)))
