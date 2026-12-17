import os, sqlite3
db = os.path.join(os.environ['LOCALAPPDATA'], 'POSApp', 'pos_data.db')
con = sqlite3.connect('file:' + db.replace('\\','/') + '?mode=ro', uri=True)
con.row_factory = sqlite3.Row
sales = con.execute('select * from sales order by id').fetchall()
for s in sales:
    print('SALE id=%s receipt=%s created=%s' % (s['id'], s['receipt_no'], s['created_at']))
    print('   subtotal=%s discount=%s tax=%s grand=%s status=%s' % (
        s['subtotal_cents'], s['discount_total_cents'], s['tax_total_cents'],
        s['grand_total_cents'], s['status']))
    items = con.execute('select * from sale_items where sale_id=? order by id', (s['id'],)).fetchall()
    for it in items:
        pr = con.execute('select name, selling_price_cents, cost_price_cents, tax_rate_bps from products where id=?', (it['product_id'],)).fetchone()
        sell = pr['selling_price_cents'] if pr else None
        cost = pr['cost_price_cents'] if pr else None
        bps  = it['tax_rate_bps']
        exp_line = sell * it['quantity']
        agree = 'AGREE' if (sell is not None and it['unit_price_cents'] == sell) else '*** UNIT DIFFERS ***'
        tax_on_line = (it['line_total_cents'] * bps) // 10000
        tax_on_cost = (cost * it['quantity'] * bps) // 10000
        print('  item sku=%s qty=%s unit_price=%s unit_cost=%s bps=%s line_total=%s' % (
            it['sku'], it['quantity'], it['unit_price_cents'], it['unit_cost_cents'], bps, it['line_total_cents']))
        print('      product sell=%s cost=%s -> unit vs sell: %s' % (sell, cost, agree))
        print('      tax if on LINE(total x bps/10000)=%s  tax if on COST(qty*cost*bps/10000)=%s' % (tax_on_line, tax_on_cost))
    print()
# Reconcile: baseline 352405 + received PO stock - sold stock = 413535?
print('== stock movement summary (reason counts) ==')
for r in con.execute('select reason, count(*), coalesce(sum(delta),0) from stock_movements group by reason order by reason'):
    print('  %-22s n=%-3s sumdelta=%s' % (r[0], r[1], r[2]))
print()
print('== PO lines (received stock) ==')
for r in con.execute('select po.reference, po.status, pol.product_id, pol.quantity, pol.unit_cost_cents, p.sku, p.name from purchase_orders po join purchase_order_lines pol on pol.purchase_order_id=po.id join products p on p.id=pol.product_id'):
    print('  %s %s pid=%s qty=%s unitcost=%s  %s %s' % (r[0], r[1], r[2], r[3], r[4], r[5], r[6]))
con.close()
