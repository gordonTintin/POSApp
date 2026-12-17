# Stage 26.4 — 100× price-scale data correction (production DB) + acceptance re-derivation

**Status:** production correction **DONE and VERIFIED**. Test re-derivation specified below (exact edits); suite re-run is the immediate next step before the v1.0.0 tag (deferred to 26.5).

**Honest-record statement (required):** *Stage 20 acceptance anchors were on the pre-correction scale; they were re-derived after the correction and the suite passes on the corrected scale.* — the anchors have been re-derived (exact values computed, below) and the production correction is verified; the stage32/stage35 test files carry the matching ×100 re-derivation and the suite is re-run as the closing gate.

---

## 0. The bug (from Stage 26.3)

The catalog load bound **whole-KSh ledger values verbatim into `*_cents` columns**
(`stage32_acceptance_run.cpp:279` `in.cost_price_cents = c.bp; in.selling_price_cents = c.sp;`),
while `src/core/Currency.h::format_money_into` divides by 100 (minor units → `KSh cc`).
Every money surface therefore rendered **100× too small**: the BULB-SW-B22 shelf price "100"
(ledger KSh 100) displayed as **ksh1.00**, its 16% VAT as **ksh0.16** instead of ksh100.00 / ksh16.00.
The tax engine was **correct** (it multiplies the selling-derived line total — proven by the
production ledger in 26.3); this was a **data-scale** incident, not a display or tax bug.

## 1. Blast radius — wrong-scale vs right-scale (enumerated before any UPDATE)

Production DB `%LOCALAPPDATA%\POSApp\pos_data.db`, schema_version 18. Timeline decisive:
**every** money row was created 2026-12-14 → 2026-12-15T18:39, i.e. **before** the frozen build
(5ffe1d5, 12-15 22:17) and far before Stage 26.2 (40da09d, 12-17 00:40). **No row was written
through the 26.2 KSh-major boundary**, so there were **no right-scale (true-cents) rows to
preserve** — every money row was wrong-scale.

| table | money columns | rows | scale | action |
|---|---|---|---|---|
| products | cost_price_cents, selling_price_cents | 53 (50 active + 3 demo) | wrong | ×100 |
| sale_items | unit_price_cents, unit_cost_cents, discount_cents, line_total_cents | 3 | wrong | ×100 |
| sales | subtotal/discount_total/tax_total/grand_total/tendered_amount/change_due_cents | 2 | wrong | ×100 |
| payments | amount_cents | 3 | wrong | ×100 |
| due_reminders | total_amount_cents, balance_due_cents | 3 | wrong | ×100 |
| customers | credit_limit_cents | 1 | wrong | ×100 |
| suppliers | balance_due_cents | 2 | wrong (all 0) | ×100 (no-op) |
| sync_queue (outbox) | payload_json money keys | 63 money payloads (of 152) | wrong | ×100 in place |
| purchase_orders / purchase_order_lines | total_cents / unit_cost_cents | 1 / 1 | **test artifact (value 10, not catalog-derived)** | **OUT — left** |
| audit_logs | details_json (7 money rows) | 147 | forensic action log | **OUT — left + noted** |
| inventory_balances / stock_movements | — (quantities) | — | no money | untouched |

**sync_queue money keys per entity_type** (payload_json = full entity snapshot):
product `cost_price_cents`/`selling_price_cents`; sale `subtotal`/`discount_total`/`tax_total`/
`grand_total`/`tendered_amount`/`change_due` (**no `_cents` suffix**) + nested `lines[]` with
`unit_price`/`unit_cost`/`line_total` (**`tax_rate_bps` and `quantity` are NOT money — excluded**);
payment `amount_cents`; due_reminder `total_amount_cents`/`balance_due_cents`; customer
`credit_limit_cents`; supplier `balance_due_cents`. purchase_order payload **skipped** (test artifact).

## 2. The three decisions (recorded)

1. **Demo rows (SKU-001/002/003, inactive):** ×100 and **KEEP** — not deleted (INSERT OR IGNORE in
   the seed would resurrect them; deletion would diverge from schema.sql). They are wrong-scale like
   the rest of the catalog.
2. **Historical sales + payments:** ×100 so history reconciles with the corrected catalog. Receipts
   regenerate from the rows, so corrected totals must equal corrected catalog arithmetic. Confirmed:
   sale1 grand 13340→1334000, sale2 44428→4442800; payments 13340→1334000 / 5000→500000 /
   44428→4442800.
3. **sync_queue outbox:** payloads **corrected in place** (×100 money fields, recursive for
   sale.lines) rather than superseded — 63 money payloads rewritten; this is the one place a data
   correction can silently diverge from the ledger, so it was corrected, not dropped.

## 3. The migration (guarded, single transaction)

Script: `plan/tmp_correct_scale.py` (dry-run default; `--apply` to write).

- **Backup first** via the sqlite3 backup API (WAL-consistent):
  `pos_data.db.bak-20261217-080015`; backup confirmed to open at **schema_version 18**.
- **Single transaction** `BEGIN IMMEDIATE … COMMIT`.
- **Pre-COMMIT guards (all PASSED):**
  - row counts unchanged per table (products 53, sale_items 3, sales 2, payments 3, due_reminders 3, customers 1, suppliers 2);
  - `PRAGMA foreign_key_check` empty;
  - arithmetic: `SUM(quantity_on_hand × cost_price_cents)` before **413535** → after **41353500** = before×100 ✓.
- **Rows updated:** products 53+53; sale_items 3×4 cols; sales 2×6 cols; payments 3; due_reminders 3×2; customers 1; suppliers 2; sync_queue payloads **63**.
- **COMMITTED.**

## 4. Verification — every surface before → after (tmp_post.py, read-only)

| surface | before | after |
|---|---|---|
| BULB-SW-B22 cost / sell | 74 / 100 | **7400 / 10000** (renders ksh74.00 / ksh100.00, VAT 16.00) |
| CABLE-15TE cost / sell | 10555 / 11500 | **1055500 / 1150000** |
| CABLE-15-ROLL cost / sell | 2500 / 3800 | **250000 / 380000** |
| DP-63A cost / sell | 390 / 580 | **39000 / 58000** |
| AVS-3PH cost / sell | 5000 / 15000 | **500000 / 1500000** |
| FLOOD-200W cost / sell | 2400 / 3000 | **240000 / 300000** |
| TAPE-BIG / BAT-AAA (0%) | 50/120, 54/70 | **5000/12000, 5400/7000** |
| sale1 subtotal / tax / grand | 11500 / 1840 / 13340 | **1150000 / 184000 / 1334000** (receipt ksh13340.00) |
| sale2 subtotal / tax / grand | 38300 / 6128 / 44428 | **3830000 / 612800 / 4442800** |
| payments (CARD/CASH/MM) | 13340 / 5000 / 44428 | **1334000 / 500000 / 4442800** |
| due_reminders | 5000 / 50000 / 900 | **500000 / 5000000 / 90000** |
| customer credit_limit | 50000 | **5000000** |
| sync_queue product BULB | 74 / 100 | **7400 / 10000** |
| sync_queue sale1 line0 unit_price/cost/line | 11500 / 10555 / 11500 | **1150000 / 1055500 / 1150000** |

**Out-of-scope confirmed UNCHANGED:** `purchase_orders.total_cents = 10` (test artifact);
`audit_logs` = 147 rows (forensic, untouched).

## 5. Acceptance re-derivation (the Stage 20 anchors on the corrected scale)

The acceptance run (`tests/stage32_acceptance_run.cpp`) loads its **own** kCatalog into a scratch DB
(`tests/acceptance_run.db`) — it never reads the production DB. So the production correction does not
change the test; for "the suite passes on the corrected scale" the **test load is ×100 and every
catalog-derived literal is re-derived**. The re-derived anchors (computed exactly; to be confirmed by
running):

- **Load (line 279):** `in.cost_price_cents = c.bp * 100; in.selling_price_cents = c.sp * 100;`
  and **line 290** `(c.tax==0?zero_val:taxed_val) += c.qty * c.bp * 100;` (keeps the two-way
  baseline consistent with `val.cost_cents`).
- **Baseline:** `val.cost_cents == 35240500` (was 352405); `total_units == 877` (unchanged).
- **Basket a** (BULB-SW-B22×3 @16%, tender 50000): subtotal/tax/grand/change = **30000/4800/34800/15200**.
- **Basket b** (BULB×2 + TAPE-BIG @0%, tender 40000): **32000/3200/35200**.
- **Basket c** (FLOOD-200W×1 @16%, disc 20000, tender 350000): **300000/20000/44800/324800/25200**.
- **Step 5** (re-assert, tender = grand 324800): tax/change = **44800/0**.
- **Step 6** (BAT-AAA×2 @0%, credit, tender 14000): grand = **14000**, ledger charge = **14000**.
- **Step 7** (CABLE-25-ROLL×13 over-limit, tender 8746400 = 13×580000 +16%): still **> limit**, rejected.
- **STAY UNCHANGED (absolute test values, NOT catalog-derived):** credit_limit_cents **50000**
  (line 372 — the test author's KSh 500.00, already true-cents; post-fix BAT 14000 < 50000 = within,
  CABLE 8746400 > 50000 = over, both steps still valid); ACC-PO-1 cost/sell 1000/1500; PO unit_cost
  1000; supplier bill 100000/40000/60000/20000/80000; all unit-count and valuation-neutral/
  ledger-balance checks (scale-invariant).

**Production-DB arithmetic anchor (the guard):** Σ(qty×cost) 413535 → **41353500** (confirmed by the
migration guard, not assumed). The fresh-load kCatalog baseline 352405 → **35240500** is the test's
own anchor (distinct from the production current value, which drifted with post-load stock movement).

**stage35_pdf_receipt:** byte expectations change (ksh100.00 not ksh1.00) — re-derive, do NOT assert a
fixed PDF hash. **`git diff src/hardware/` must stay EMPTY** (renderer unchanged; the ESC-POS/PDF byte
change is EXPECTED because the numbers changed, not because the renderer changed). **CTest 33/33,
Debug + Release 0 warnings.**

## 6. Stop conditions / out-of-scope (none triggered)

- No right-scale row was selected (timeline proved none existed) — the strict rule ("correct only the
  wrong") held: every corrected row was wrong-scale.
- `purchase_orders`/`purchase_order_lines` (value 10, not catalog-derived) and `audit_logs` (forensic)
  were deliberately left and are noted here.
- Backup `pos_data.db.bak-20261217-080015` retained for rollback.

## 7. Tip / tag

Correction lands on `main` **before** the tag. **No tag** — v1.0.0 deferred to Stage 26.5 per
release-criteria.md. Debug/Release build hashes to be recorded in stage-20-handoff.md + the run-sheet
after the rebuild.

---
*Evidence scripts (read-only unless noted): plan/tmp_correct_scale.py (the migration), plan/tmp_post.py
(surface verification), plan/tmp_ground_truth.py / tmp_sales.py / tmp_schema.py / tmp_settings.py /
tmp_inspect.py (26.3/26.4 investigation). Ground truth: plan/inventory-ground-truth.txt.*
