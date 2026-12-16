"""Read-only POS analytics exposed to Hermes Agent.

Opens pos_data.db in read-only URI mode so reporting can never take a
write lock on the live transactional database.

Set POS_DB_PATH to override the database location (default: pos_data.db).

All queries are read-only, bounded and sargable: date filters use a UTC day
range (so the ledger index is used) and every result set has a row cap so a
large catalog cannot blow up the agent's memory.
"""

import json
import os
import sqlite3
from contextlib import closing
from datetime import date, datetime, timedelta, timezone

DB_PATH = os.environ.get("POS_DB_PATH", "pos_data.db")

# Hard caps so a single report can never allocate an unbounded result set.
MAX_LOW_STOCK_ITEMS = 500
MAX_VELOCITY_ITEMS = 2000

# created_at is stored as ISO-8601 UTC, so lexical comparison over the day
# range is equivalent to chronological comparison and keeps idx_sales_created
# usable (unlike date(created_at) = ?).
_DAY_RANGE = (
    "created_at >= ? AND created_at < "
    "strftime('%Y-%m-%dT%H:%M:%fZ', date(?, '+1 day'))"
)


def _conn() -> sqlite3.Connection:
    return sqlite3.connect(f"file:{DB_PATH}?mode=ro", uri=True)


def get_daily_sales_summary(date_str: str = None) -> str:
    """Gross/net sales, transaction count, avg basket for one day (YYYY-MM-DD, UTC)."""
    date_str = date_str or date.today().isoformat()
    with closing(_conn()) as c:
        row = c.execute(
            f"""
            SELECT COUNT(*),
                   COALESCE(SUM(subtotal_cents), 0),
                   COALESCE(SUM(discount_total_cents), 0),
                   COALESCE(SUM(tax_total_cents), 0),
                   COALESCE(SUM(grand_total_cents), 0)
            FROM sales
            WHERE status = 'COMPLETED' AND {_DAY_RANGE}
            """,
            (date_str, date_str),
        ).fetchone()
        tenders = c.execute(
            f"""
            SELECT tender_type, COUNT(*), COALESCE(SUM(grand_total_cents), 0)
            FROM sales
            WHERE status = 'COMPLETED' AND {_DAY_RANGE}
            GROUP BY tender_type
            """,
            (date_str, date_str),
        ).fetchall()
    count, subtotal, discount, tax, gross = row
    return json.dumps({
        "date": date_str,
        "transaction_count": count,
        "subtotal_cents": subtotal,
        "discount_cents": discount,
        "tax_cents": tax,
        "gross_sales_cents": gross,
        "net_sales_cents": gross,  # gross already net of discounts, inclusive of tax
        "avg_basket_cents": (gross // count) if count else 0,
        "by_tender": [
            {"tender_type": t, "count": n, "total_cents": total}
            for t, n, total in tenders
        ],
    })


def get_low_stock_report() -> str:
    """Items at or below reorder level."""
    with closing(_conn()) as c:
        rows = c.execute(
            """
            SELECT p.sku, p.name, p.reorder_level, b.quantity_on_hand
            FROM products p
            JOIN inventory_balances b ON b.product_id = p.id
            WHERE p.is_active = 1 AND b.quantity_on_hand <= p.reorder_level
            ORDER BY (p.reorder_level - b.quantity_on_hand) DESC
            LIMIT ?
            """,
            (MAX_LOW_STOCK_ITEMS,),
        ).fetchall()
    return json.dumps({
        "count": len(rows),
        "truncated": len(rows) >= MAX_LOW_STOCK_ITEMS,
        "items": [
            {"sku": sku, "name": name, "reorder_level": rl, "quantity_on_hand": qty}
            for sku, name, rl, qty in rows
        ],
    })


def get_inventory_velocity_forecast(days: int = 14) -> str:
    """Avg daily units sold over the last `days`, projected days of cover.

    The window is aggregated once (single pass over the window's sale_items)
    and joined to the catalog, instead of running one correlated subquery per
    product.
    """
    days = max(1, int(days))
    # timezone-aware UTC (datetime.utcnow() is deprecated in Python 3.12+).
    # The '.000Z' suffix keeps the bound inclusive of the whole starting
    # second for timestamps that carry milliseconds.
    since = (datetime.now(timezone.utc) - timedelta(days=days)).strftime(
        "%Y-%m-%dT%H:%M:%S.000Z"
    )
    with closing(_conn()) as c:
        rows = c.execute(
            """
            SELECT p.sku, p.name, b.quantity_on_hand,
                   COALESCE(v.units_sold, 0) AS units_sold
            FROM products p
            JOIN inventory_balances b ON b.product_id = p.id
            LEFT JOIN (
                SELECT si.product_id, SUM(si.quantity) AS units_sold
                FROM sale_items si
                JOIN sales s ON s.id = si.sale_id
                WHERE s.status = 'COMPLETED' AND s.created_at >= ?
                GROUP BY si.product_id
            ) v ON v.product_id = p.id
            WHERE p.is_active = 1
            LIMIT ?
            """,
            (since, MAX_VELOCITY_ITEMS),
        ).fetchall()
    items = []
    for sku, name, qty, units_sold in rows:
        avg_daily = units_sold / days
        items.append({
            "sku": sku,
            "name": name,
            "quantity_on_hand": qty,
            "units_sold_last_days": units_sold,
            "avg_daily_sales": round(avg_daily, 3),
            "projected_days_of_cover": round(qty / avg_daily, 1) if avg_daily > 0 else None,
        })
    return json.dumps({
        "window_days": days,
        "since": since,
        "count": len(items),
        "truncated": len(items) >= MAX_VELOCITY_ITEMS,
        "items": items,
    })


if __name__ == "__main__":
    print(get_daily_sales_summary())
    print(get_low_stock_report())
    print(get_inventory_velocity_forecast())
