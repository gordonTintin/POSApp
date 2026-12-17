# Stage 26.3 — Inventory price/tax audit (read-and-report)

**Date:** 2026-12-17 · **Mode:** READ-ONLY (production DB opened `file:...?mode=ro`; no price, cost, tax, or DB write in this stage)
**Scope:** the boundary where product fields meet the screen — `cost_price_cents` (buying) vs `selling_price_cents` (shelf) vs `tax_rate_bps` — on Inventory, the Product form, Checkout, receipts (PDF/ESC/POS), barcode labels, and Reports/Dashboard. The tax *cart* arithmetic (Stage 26 §2.1) is **not** re-proven; this audit checks that the shelf shows selling, that buying is never shown as shelf, and that the tax line is computed **on** the selling field.
**Evidence:** `plan/inventory-ground-truth.txt` (full 53-row dump, raw as stored) · dump scripts `plan/tmp_ground_truth.py`, `plan/tmp_sales.py`, `plan/tmp_settings.py` · production DB `%LOCALAPPDATA%\POSApp\pos_data.db` (405,504 bytes, schema_version 18).

---

## 0. Verdict — read this first

1. **No field swap exists anywhere.** Every screen shows the field the DB says it should: Inventory's "Price" column is `selling_price_cents`; the Product form loads and saves cost→cost, price→price, bps→bps (round-trip verified, no corruption path); Checkout unit price is `selling_price_cents`; no receipt, label, or report surface shows cost as a price.
2. **The tax engine multiplies the SELLING field — proven by the production ledger, not just the code.** Sale 1 recorded tax = 1840 = 11500 × 1600/10000 (on cost it would be 1688); Sale 2 tax = 6128 = 5520 + 608 (on cost 5466). The prompt's most-serious scenario (taxing 74 instead of 100 → 11.84 instead of 16.00) **did not happen**.
3. **No DB row is swapped against the normalization catalog (data bug EXCLUDED).** All 50 active rows have cost < selling, zero margin ≤ 0, zero NULL/zero prices, and every row equals the hand-checked `kCatalog` (the baked copy of `catalog-normalization.md` in `tests/stage32_acceptance_run.cpp:119-170`) exactly — including the prompt's own example: DP-63A is cost 390 / sell 580, matching the ledger's BP 390 / SP 580. The feared load-time swap is not in the DB.
4. **No read-path bug (EXCLUDED).** Reports gross sales = `SUM(subtotal_cents)` (selling-derived); profit = selling revenue − cost COGS; stock valuation = `qty × cost_price_cents`. Gross is never `cost × qty` anywhere.
5. **THE FINDING — a 100× unit-scale mismatch at the product-price boundary (a load-time unit bug, present since the catalog load, sitting in production).** The 50 catalog products store **whole-KSh ledger values in the `*_cents` columns** (the load binds the ledger's KSh integers verbatim: `in.cost_price_cents = c.bp`), while the single money formatter in the codebase divides by 100 (`Currency.h` contract: "All monetary values are int64 minor units"). Consequence: the bulb whose ledger shelf price is **KSh 100** renders **1.00** on every surface, and its 16 % VAT line renders **0.16** where the shop's arithmetic says **16.00**. *That* is the "buying/selling getting mixed up with the tax math" the report describes — it is a scale bug, not a field-swap, and it is why the tax *looks* wrong on screen even though the tax path is provably correct.

**Per the prompt's rules this is a stop-and-report item.** It is a data-scale problem (stored values vs the formatter's unit contract), not a `src/ui/` display bug: no UI-only change can make the bulb display 100.00 — every surface is internally consistent with the schema contract; the contract itself disagrees with the shop's price list. The fix is a later prompt (data correction or unit-convention change) **with the acceptance run**. Nothing was changed in this stage.

---

## 1. Ground truth from the DB (not from the screens)

Full dump: `plan/inventory-ground-truth.txt` (53 rows = 50 active catalog + 3 inactive demo SKU-001/002/003; values **raw as stored**).

| Check | Result |
|---|---|
| Rows with cost > selling | **0** (the mix-up signature the prompt feared) |
| Rows with margin ≤ 0 | **0** (a cost entered as selling would show margin 0; a selling entered as cost would show negative — neither exists) |
| Absurd margins | none; margin range 10…10,000 (raw units), all cost < selling |
| NULL / zero prices or tax_bps | **0 / 0 / 0** |
| Rows equal to the normalization catalog | **all 50** (hand-checked `kCatalog`, `stage32_acceptance_run.cpp:119-170`) |
| `tax_rate_bps = 1600` | 48 active catalog rows |
| Zero-rated rows (`0`) | **BAT-AAA** (54/70, qty 20), **TAPE-BIG** (50/120, qty 47) — exactly the two the normalization doc names; plus inactive SKU-003 |
| Other rates | 1 @1500 and 1 @500 — both inactive demo rows |
| `_per_m` SKUs | **none exist** — metered rows use the `-M` suffix with `unit_type=METER` (CABLE-100-LOOSE-M, CABLE-15-TRONIC-M, CABLE-15TWE-M, CABLE-25-LOOSE-M, CABLE-25TWE-M); rolls use `-ROLL` (CABLE-15-ROLL, CABLE-25-ROLL) plus CABLE-40 / CABLE-60-ASL (`unit=ROLL`) |
| Load assertion 352,405 | load-time Σ qty×cost = 352,405 (asserted in stage32); **current** Σ = 413,535 — expected drift from post-load stock movements (RESTOCK n=52 Σ+892 units, SALE n=3 Σ−5, DAMAGE n=3 Σ−300, one PO line CABLE-15TE), not a bug |

**The prompt's stop-and-report example is specifically refuted:** "Double pole 63A" in the DB is cost **390**, sell **580** — the ledger's BP/SP in the correct columns. If the load had swapped them, the margin column in the ground-truth file would read −190 on that row; it reads +190.

The `catalog-normalization.md` file itself is not tracked (it is referenced from the stage32 test header as the source of the hand-checked catalog; the values live in `kCatalog`). Cross-checks below use `kCatalog` + the prompt's own ledger values + the production sales.

---

## 2. The tax engine: which field does it multiply?

**Code.** `App::compute_totals` (`App.cpp:1321-1347`) and `SalesRepository::record_sale` (`SalesRepository.cpp:94-148`) run the identical rule: per line, `tax = (line_total × bps) / 10000` where `line_total = unit_price × qty` and `unit_price` is populated from `prod->selling_price_cents` (`checkout_page.cpp:182,199`; `App.cpp:1183`). `record_sale` recomputes server-side and **the DB value wins over any client value** (`:107-108`). `unit_cost_cents` is copied for profit reporting but **never enters the tax or total arithmetic**.

**Production proof (this is the ground truth the audit reads, not the formula):**

| Sale | Item | unit_price stored | product sell | product cost | line_total | tax recorded | tax on SELLING | tax on COST |
|---|---|---|---|---|---|---|---|---|
| RCP-…-000001 | CABLE-15TE ×1 | 11500 | 11500 ✅ | 10555 | 11500 | **1840** | 11500×1600/10000 = **1840** ✅ | 10555×1600/10000 = 1688 |
| RCP-…-000002 | CABLE-15TE ×3 | 11500 | 11500 ✅ | 10555 | 34500 | (part of) | 5520 | 5066 |
| RCP-…-000002 | CABLE-15-ROLL ×1 | 3800 | 3800 ✅ | 2500 | 3800 | **6128 total** | 608 → 5520+608 = **6128** ✅ | 400 → 5466 |

Both completed sales' `payments` rows (CARD **13340**, MOBILE_MONEY **44428**) equal the sale `grand_total_cents` **exactly**, in the same stored units. The money that actually moved through the till is on the same scale as the ledger prices — and the tax the ledger holds is the **selling-base** tax to the last cent.

**Conclusion: the tax engine multiplies the line total derived from `selling_price_cents`.** For the worked bulb it computes `100 × 1600 / 10000 = 16` (raw) — *not* `74 × 1600 / 10000 = 11` (raw). The incident scenario (verified tax path failing ground truth) is **excluded**.

---

## 3. Screen-by-screen read vs ground truth

All money surfaces format through one function: `format_money_into` (`src/core/Currency.h:19-49`) — `units = value/100; cents = value%100`, printed `%llu.%02u`. UI call site `money_buf` (`ui_common.h:187`). Receipts/labels pass the production `currency_label`, which is **`ksh`** (live `app_settings` dump, §5.4).

### 3.1 Inventory list (`src/ui/pages/inventory_page.cpp`)
Columns (`:138-145`): SKU · Name · Category · Spec · Unit · **Price** · Stock · (actions).
- "Price" cell (`:206-207`): `money_buf(price_buf, row.product.selling_price_cents)` — **the selling field. Correct field.** Header "Price" = shelf price ✅.
- **There is no Cost column and no tax column on this page** — the buying price and the rate are not shown here at all, so no swap is possible on this screen.
- Displayed value for the bulb: `100` → **"1.00"** (scale issue, §5).

### 3.2 Product edit form (`src/ui/pages/catalog_forms.cpp`, open/save in `App.cpp`)
- Prefill (`App::open_edit_product`, `App.cpp:1551-1556`): Cost ← `to_string(base.cost_price_cents)`, Price ← `to_string(base.selling_price_cents)`, Tax bps ← `to_string(tax_rate_bps)` — raw integers, **each field loads its matching column**.
- Save (`App::save_product`, `App.cpp:1576-1578`): `in.cost_price_cents = parse_i64(product_form_.cost); in.selling_price_cents = parse_i64(product_form_.price); in.tax_rate_bps = parse_i64(product_form_.tax_bps)` — **round-trips to the same columns. No path writes selling into cost (or vice versa). The "next edit corrupts the row" scenario is excluded.**
- Section heading (`catalog_forms.cpp:74`): `"Pricing (integer cents, tax in basis points)"`; fields `InputTextWithHint("Cost", "cents", …)`, `("Price", "cents", …)`, `("Tax bps", "1500 = 15%", …)`.
- Live preview (`:87-92`): `"Shows as  cost %s  ·  price %s"` with both fields run through `money_buf` → **divided by 100**. Editing the bulb: fields contain **74 / 100 / 1600**, preview reads **"cost 0.74 · price 1.00"**. This is the sharpest visual of the scale split (§7).

### 3.3 Checkout (`src/ui/pages/checkout_page.cpp`)
- Cart line unit price: `p.price_cents = prod->selling_price_cents` (`:182,199`), displayed `money_buf(unit_buf, l.unit_price)` (`:285`); line total `l.unit_price * l.quantity` (`:289`). **Selling field ✅.**
- Totals block (`:346-367`): "Subtotal" = `totals.subtotal` (= Σ selling×qty), "Discount", the VAT row labelled by `vat_total_label(cart)` (`:359` — "VAT 16%" / "Zero-rated" / "VAT" for mixed carts, per Stage 26.1) with `totals.tax`, "Total" = `totals.grand` — all from `App::compute_totals` (the Stage-26-verified, selling-based algorithm). Discount/Tendered inputs are true KSh major units since Stage 26.2 (`major_to_cents`, `ui_common.h:230-282`).
- **Correct fields; every value displayed via the /100 formatter (§5). No cost anywhere on the screen.**

### 3.4 Receipts — PDF, text, ESC/POS (`src/hardware/ReceiptFormatter.cpp`, `ReceiptPdf.cpp`)
- Lines: `money(l.line_total, label)` (text `:76`, ESC/POS `:106`) — **line total, never unit price, never cost.**
- Block: `Subtotal / Discount / Tax / TOTAL / Tender / Change` all from `r.subtotal / r.discount_total / r.tax_total / r.grand_total / r.tendered / r.change_due` (text `:79-84`, ESC/POS `:109-114`), where `money(minor,label) = format_money(minor,label)` (`:12-14`) → /100 with the `ksh` label.
- PDF tax breakdown `tax_breakdown` (`:45-59`): per line `tax_cents += (line_total × rate)/10000`, grouped by rate — **the exact `record_sale` rule** (comment `:41-44`), so the PDF cannot disagree with the stored tax.
- **Cost appears nowhere on any receipt format.** ✅

### 3.5 Barcode label (`src/hardware/BarcodeLabel.cpp:55-81`, `App.cpp:2960-2962`)
`label.price_cents = p->base.selling_price_cents` → `format_money(price_cents, "ksh")`. **Selling field ✅** — the physical shelf label of the bulb prints **ksh1.00** (scale issue, §5). This is the most customer-visible manifestation: a bulb the shop prices at KSh 100 carries a printed shelf label of ksh1.00.

### 3.6 Reports / Dashboard (`src/db/ReportsRepository.cpp`, `reports_page.cpp`, `dashboard_page.cpp`)
| Figure | SQL source | Field used | Verdict |
|---|---|---|---|
| Gross sales (day, `reports_page.cpp:114`; dashboard card `:153`) | `SUM(subtotal_cents)` of COMPLETED sales (`:43-57`) | selling-derived | ✅ |
| Per-cashier gross | `SUM(grand_total_cents)` | selling-derived | ✅ |
| Top sellers | `SUM(sale_items.line_total_cents)` | selling-derived | ✅ |
| Revenue (net of tax) / Gross profit (`reports_page.cpp:74-78`) | `revenue_net = Σ line_total − Σ(line_total×bps/10000)`, `cost = Σ unit_cost_cents × quantity` (`profit_summary_range`, `:208-231`) | selling for revenue, **cost for COGS** | ✅ |
| Stock at cost (`reports_page.cpp:86`) | `SUM(quantity_on_hand × cost_price_cents)` (`stock_valuation`, `:236+`) | **cost** | ✅ (stage32 asserts 352,405 on the load) |
| Credit summary | `SUM(grand_total_cents)` | selling-derived | ✅ |

**No read-path bug: gross sales is never `cost × qty`, and profit/valuation use cost exactly where they should.**

---

## 4. The one product worked end to end — BULB-SW-B22 (id 90)

**DB (raw as stored):** cost = **74**, sell = **100**, tax_rate_bps = **1600**, qty on hand = 50. Ledger: BP 74 / SP 100, VAT 16 %. Expected shop arithmetic for 1 pc: shelf **KSh 100.00**, VAT **KSh 16.00**, grand **KSh 116.00**.

| Surface | What it shows | Field shown | Verdict |
|---|---|---|---|
| Inventory "Price" column | **1.00** | selling (100) | right field, **scale 100× small** |
| Product form fields | Cost **74** · Price **100** · Tax bps **1600** | each its own column | ✅ round-trips |
| Product form preview | "cost **0.74** · price **1.00**" | same strings, /100 | scale split visible in one line |
| Checkout, 1 pc | unit **1.00**; Subtotal **1.00**; "VAT 16%" row **0.16**; Total **1.16** | selling; tax = 100×1600/10000 = 16 (raw) | right field, right base, **scale** |
| Receipt (text/ESC/POS/PDF) | `ksh1.00` line; Subtotal `ksh1.00`; Tax `ksh0.16`; TOTAL `ksh1.16` | line_total; tax 16 (raw) | no cost anywhere; **scale** |
| Barcode label (printed) | **ksh1.00** | selling | **scale — printed on the shelf** |
| Dashboard / Reports gross | the day's gross pool contains **100** (raw) → renders **1.00** | selling subtotal | right field, **scale** |

**The tax arithmetic the screen performs:** `100 × 1600 / 10000 = 16` (raw stored units), on the **selling** field (the cost field would give `74 × 1600 / 10000 = 11`, raw). It renders as **0.16**, not 16.00 — because the formatter divides by 100. **The engine multiplies selling, not cost.** What is wrong is the absolute scale of everything displayed, uniformly, across every money surface.

---

## 5. Where the scale comes from (the mechanism)

1. **Formatter contract.** `Currency.h:10-11`: "All monetary values are int64 minor units (cents). Formatting … happens only at the UI / receipt layer." `format_money_into` divides by 100, full stop. One formatter for all money in the app.
2. **The catalog load dropped the unit.** The normalization catalog's ledger values are **whole-KSh** (the prompt itself reads them that way: "SP 100", tax "16.00"; real-world sanity: a 100 m 1.5 mm² T&E roll at 11,500, a 12 W bulb at 150, M-Pesa tendering 44,428). The loader — `stage32_acceptance_run.cpp:275-283` (`in.cost_price_cents = c.bp; in.selling_price_cents = c.sp`) and the same bind path in `ProductRepository::create_electrical/update_electrical` (`:314-315`, `:396-397`, verbatim) — put those KSh integers into the `*_cents` columns with **no ×100**. The production DB matches `kCatalog` to the digit, so what you see is what the load did.
3. **Stage 26.2 widened the split.** 26.2 converted the cashier money inputs (Discount, Tendered, credit limit, payment/reversal amounts) to true KSh major-unit input — `major_to_cents` multiplies by 100 before storage, so a typed "5.50" stores **550 real cents**. It deliberately left the product form on raw integer-cents input (26.2b scoped only `money_forms`/supplier bills). **The cart now holds two money scales at once:** product prices in "ledger-KSh-in-cents-columns" and discounts/tender in "true cents". Integer arithmetic keeps the totals internally consistent — a "5.50" KSh discount (550 raw) off a bulb line (100 raw) is exactly what a cashier would literally type and the till would happily compute.
4. **The label says ksh.** Live `app_settings` (read-only dump, `plan/tmp_settings.py`): `currency_label = ksh` (the seed default `$` in `Migration.cpp:209` was changed in-DB; `shop_name = Electrical Store`, `receipt_header = ELECTRICAL STORE`, `schema_version = 18`). So receipts **literally print "ksh1.00"** for the bulb and "ksh444.28" for a sale whose M-Pesa tender was **44,428** on the ledger scale. The tender row on that receipt under-states by 100× the money that actually arrived.
5. **Import contract.** The bulk-import page and CSV export use the raw column names `cost_price_cents, selling_price_cents` (`bulk_import_page.cpp:8`, `App.cpp:2462/3241-3357`) — a price list imported as KSh integers silently reproduces the bug; imported as true cents, it agrees with the formatter. The contract says cents; the catalog load supplied KSh. The inconsistency is at exactly this boundary.

---

## 6. Classification per finding (prompt taxonomy)

| # | Candidate | Classification | Evidence |
|---|---|---|---|
| 1 | Tax engine taxing cost instead of selling | **Excluded — not a bug** (the incident scenario did not happen) | §2: production sales 1840 (not 1688) and 6128 (not 5466); code `record_sale` recomputes from selling, DB wins |
| 2 | DB rows swapped vs normalization doc (data bug, load swap) | **Excluded** | §1: 0 rows cost>selling, 0 margin≤0; all 50 rows equal `kCatalog`; DP-63A = 390/580 as the ledger says |
| 3 | Read-path bug (gross/valuation on wrong column) | **Excluded** | §3.6: gross = selling subtotals; COGS/valuation = cost |
| 4 | Display bug — field swap (cost shown as price or vice versa) | **None** | §3: every surface shows the correct field; form round-trips columns (`App.cpp:1576-1578`) |
| 5 | **Unit-scale mismatch: whole-KSh stored in `*_cents` columns (load-time unit bug, in production since the catalog load)** | **THE FINDING — stop and report.** Not a UI-only display bug (no `src/ui/` change can fix a 100× that lives in the stored data vs the formatter contract); not a row swap; it is the data-scale question the prompt reserves for its own fix prompt | §5 mechanism; §4 uniform 100× across all surfaces |

Finding 5 is the load-bug analogue the prompt singles out as "the most important thing this prompt can find": the catalog load has been running in production with prices 100× the schema's unit, and it is invisible to every check that compares fields to fields (which is why the tax path verified clean in Stage 20/26 while the shop sees wrong numbers).

---

## 7. The "mixed up with the tax math" reproduction — exact screen, exact two numbers

The perception that "buying and selling are mixed up with the tax math" has no field-swap behind it. The exact reproductions:

1. **Checkout, VAT row (primary — this is the "tax math" the report saw).** Cart = 1× BULB-SW-B22. The "VAT 16%" row shows **0.16**. The shop's arithmetic (16 % of KSh 100) says **16.00**. Two numbers: **0.16 vs 16.00**. The tax line looks as if it was computed on the wrong number — it was computed on the right number (the selling field, 16 raw) at the wrong scale.
2. **Product edit form (sharpest visual).** The "Price" field contains **100** (the ledger's KSh 100, in the correct column) and the live preview two lines below reads "price **1.00**". Two numbers: **100 vs 1.00**, in the same modal, same column.
3. **Inventory "Price" column.** Shows **1.00**; the shelf price the shop knows is **100**.
4. **Printed shelf label.** **ksh1.00** for the bulb — the physical receipt of the mix-up, on the shelf, since the first label print.

None of these involves the cost field (74) at all. "Mixed up with the tax math" = *the tax of a KSh-100 product displays as 0.16*, which reads to the eye like "they taxed the wrong column". They taxed the right column at 1/100 scale.

---

## 8. Stop condition (per the prompt's rules)

**STOP — a data-scale problem is found; the fix is its own prompt, with the acceptance run.** No price, cost, tax, or DB value was changed in this stage (DB opened read-only; the only writes are the `plan/` evidence files and this report).

The fix prompt must first make the **unit-convention decision**, because two different one-line fixes exist with opposite blast radii:

- **Option A — rescale the data to true minor units (recommended, consistent with the `Currency.h` contract and with Stage 26.2's KSh-major inputs):** a data correction multiplying the 50 catalog products' `cost_price_cents`/`selling_price_cents` by 100 (decision needed: the 3 inactive demo rows, the import contract, and the **historical rows** — the 2 sales' `sale_items.unit_price_cents`/`unit_cost_cents`, the `sales` totals, and the 3 `payments` rows are all on the same raw scale; either rescale history too or accept it as-is). Re-freeze every affected baseline: stage32's 352,405 → 35,240,500 (877 units unchanged), all tax/total literals in the acceptance run, stage35 receipt byte expectations, 33/33 CTest.
- **Option B — declare product prices stored in KSh major units:** a schema-semantic change; every formatter/receipt/report/payment boundary would need a product-price exception; contradicts 26.2's `major_to_cents` model and the single-formatter invariant; broad blast radius. Not recommended.

Either option **needs the full acceptance run** (stage32 + stage35 + 33/33 + 0-warning Debug/Release + hardware diff empty) — a price value proven in Stage 20 may not drift without it. No UI-only display fix exists, so the 26.1/26.2 gate set alone (without the acceptance run) is insufficient here.

---

## 9. Recommendation (one line)

**Rescale the 50 catalog products' stored cost/selling prices ×100 to true minor units (plus the historical sale/payment rows — the decision), in a data-correction prompt with the full acceptance run; no `src/ui/` change and no tax-path change are needed — the tax path is verified correct on the selling field, and the "mix-up" is a load-time unit bug, present since the catalog load, not a field swap.**

---

## Appendix — method, files, state

- **DB access:** `%LOCALAPPDATA%\POSApp\pos_data.db`, Python 3.14 `sqlite3` opened `file:...?mode=ro` (read-only URI). Dumped 2026-12-16/17 UTC. No write of any kind.
- **Ground truth file:** `plan/inventory-ground-truth.txt` — 53-row raw dump (id, sku, name, cost, sell, margin, tax_bps, unit, active, qty), flags, tax distribution, zero-rated list, metered/roll list, NULL/zero sanity, load-assertion cross-check (413,535 current vs 352,405 load, drift explained), worked-example rows, and the full 2-sale cross-check (unit_price vs sell AGREE on all 3 items; tax on selling vs on cost, both sales).
- **Dump scripts (kept as evidence):** `plan/tmp_ground_truth.py`, `plan/tmp_sales.py`, `plan/tmp_settings.py` (settings + payments dump).
- **Live settings dump (this stage):** `currency_label=ksh`, `default_tax_bps=0`, `low_stock_threshold=10`, `shop_name=Electrical Store`, `receipt_header=ELECTRICAL STORE`, `receipt_footer=Thank you for your purchase`, `schema_version=18`, paths empty. Payments: CARD 13340 (sale 1), MOBILE_MONEY 44428 (sale 2), CASH 5000 (a due-reminder, unrelated to catalog).
- **Key code references:** `src/core/Currency.h:19-49` (formatter /100) · `src/ui/ui_common.h:187,196,230-282` (money_buf, tax_label, major_to_cents/cents_to_major) · `src/ui/pages/inventory_page.cpp:138-145,206-207` · `src/ui/pages/catalog_forms.cpp:74-92` · `src/ui/App.cpp:1183-1184,1321-1347,1551-1556,1576-1578,2960-2962,3241-3357` · `src/ui/pages/checkout_page.cpp:182,199,285,289,346-367` · `src/ui/pages/reports_page.cpp:74-86,114` · `src/ui/pages/dashboard_page.cpp:153,154` · `src/db/ReportsRepository.cpp:43-57,208-231,236+` · `src/db/SalesRepository.cpp:94-148` · `src/hardware/ReceiptFormatter.cpp:12-14,45-59,76,79-84,106,109-114` · `src/hardware/BarcodeLabel.cpp:55-81` · `tests/stage32_acceptance_run.cpp:119-170,275-283,291-296` · `src/db/Migration.cpp:209`.
- **Git state at report time:** `main` @ a75fba9 (docs, post-26.2), clean tree except untracked `plan/` evidence files; no tags; working DB untouched (mtime from shop use only).
- **Note on stage numbering:** `stage-26-assessment.md` had assigned "26.3" to a reports-chart item; this audit (per the prompt) takes the 26.3 label for this window, and the reports-chart line is superseded/pending behind the unit-convention decision (its chart would plot the wrong scale until the decision lands).
