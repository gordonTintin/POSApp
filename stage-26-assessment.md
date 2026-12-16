# Stage 26 — assessment and staged delivery plan

**Date:** 2026-12-16 · **Tip assessed:** `cdf9422` (docs, over `5ffe1d5` Stage 25 code) · **Status:** documents only — no code, no commit, no tag, no push.

This is the assessment + stage plan the prompt asked for. The push assessment is a **separate, already-completed** job (`repo-assessment-report.md`, untracked, on disk) — see §7. The two reports are not merged.

> **Location note:** written to the OpenCode plan directory because plan mode restricts writes. It belongs at the repo root as `J:\hermes\POSApp\stage-26-assessment.md` alongside the other stage reports — move it (or ask the implementation agent to) before committing.

---

## 0 — Method

Read in the order the prompt specified: `stage-20-handoff.md` (TIP STATE), `release-note-v1.0.0-proposed.md` (**missing — see §6**), `ui-plan.md`, `ui-1x-scope.md` (**absent**; `plan/next-decision.md` reconstructs 1.x scope), `invariants-and-tests.md`, `build-flakes.md`, `plan/next-decision.md`, Stage 25 DPI report, plus `release-criteria.md`, `pre-ship-checklist.md`, Stage 24 report.

Code read for the classification (file:line evidence throughout): `src/ui/pages/checkout_page.cpp` (full), `dashboard_page.cpp`, `reports_page.cpp`, `settings_page.cpp`, `customers_page.cpp`, `inventory_page.cpp`, `src/ui/App.cpp` (submit_code / add_to_cart / complete_sale / compute_totals / save_setting / draw_header_bar), `src/ui/ui_common.h` (tokens, kSmartTableFlags, smart_table_height, money_buf), `src/db/SalesRepository.cpp` (record_sale in full), `src/db/SettingsRepository.cpp`, `src/db/Migration.cpp` (seeds, v10), `src/db/CustomerRepository.cpp` (record_payment / reversal), `src/db/ShopSettings.*`, `src/core/Currency.h`, `src/hardware/ReceiptFormatter.*`, `ReceiptPdf.cpp`, `schema.sql`.

Git-history checks: `git log -S` for graph code in `reports_page.cpp` (all history), full commit list for `reports_page.cpp`, `git tag -l` (empty), working-tree status.

File state wins over the prompt everywhere; every "the prompt said X" below is resolved against the tree.

---

## 1 — Classification table

Type key: **bug** (something wrong) · **missing feature** · **schema change** · **ledger change** (behaviour that writes/money math) · **UI-only** · **behaviour change**.

| # | Item (as raised) | What it actually is | Touches | Breaks if done wrong | Bucket |
|---|---|---|---|---|---|
| 1a | "Automatic tax" | **Missing behaviour, not a bug in the math.** `default_tax_bps` is seeded ('0', Migration.cpp:208), whitelisted (SettingsRepository.cpp:70), validated 0..10000 (:114), shown in Settings — and **consumed nowhere**. Repo-wide grep: only those three files + App.cpp:2764 (save routing). Sale tax comes solely from per-product `tax_rate_bps` (SalesRepository.cpp:94-108, DB wins over client). A shop-level "automatic tax" that does nothing. | tax engine: `SalesRepository::record_sale` (or a `tax_enabled` switch) + receipt; no schema change needed (the key exists) | wrong tax on every receipt if wired without tests; the acceptance run exists for exactly this | **Tax arc (26.5)** — ledger behaviour, acceptance re-run required |
| 1b | "…and it's in cents" | **Not a wrong number** (see §2.1 — the tax path is consistent). It is the **raw-cent input fields**: "Discount (cents)" (checkout_page.cpp:267), "Tendered (cents)" (:317), "Credit limit (cents)" (customers_page.cpp:96), "amount (cents)" (customers_page.cpp:139). The UI asks for cents; the shop thinks in shillings. Major-unit input is a **behaviour change** at the UI input boundary (new parse path; storage stays integer cents). | checkout_page, customers_page, money_forms (payment amount preview); App parse helpers | a mis-parsing money entry corrupts tendered/discount values; invariant "src/ui formats for display only" is extended to input — needs invariants-doc update + tests | **Decision item** — keep cents + clearer labels (small UI, 26.2) **or** major-unit input (own careful stage, not bundled) |
| 1c | "…and it's in cents" (display half) | **No bug.** `money_buf` → `format_money_into` (Currency.h:19-49) always writes `%llu.%02u` — every money value, including the Tax line (checkout_page.cpp:291) and post-sale Tax (checkout_page.cpp:432), is formatted to 2 decimals. Receipts print `money(tax_total, currency_label)` with the label. Product form "Tax bps" input is hint-documented ("1500 = 15%", catalog_forms.cpp:82). | nothing | — | **No change** (evidence in §2.1) |
| 2 | "I want a currency setting under Settings" | **Exists, wired, but only as a generic row.** `currency_label` seeded '$' (Migration.cpp:209), read via `ShopSettings::currency_label()` (ShopSettings.cpp:48-51, default "$"), consumed by receipts (ReceiptFormatter.cpp:62,91; ReceiptPdf.cpp:50), barcode labels, printer-test page (App.cpp:2827,2841,2854). Settings page surfaces it only inside the raw key/value dump — no widget, no preview. What is missing: a labelled widget + symbol preview. **Symbol in the UI** = threading the label into `money_buf` call sites (UI-only, mechanical). **Decimal places** = formatter change (core) — not asked and not needed: KES uses cents and the formatter's 2 decimals are correct. **Per-shop stored units** = migration — NOT being asked; stored units never change. | settings_page.cpp, ui_common.h money_buf threading (if symbol preview), ShopSettings (read-only) | nothing if kept display-only; a migration would be the break — avoid | **26.1** (UI-only) |
| 3 | "Settings page should be revisited" | **UI-only, real gaps.** The page dumps **every** `app_settings` row alphabetically (settings_page.cpp:51-52 ← App.cpp:2742 `settings_repo_.all()` ← `SELECT key, value … ORDER BY key`). All seeded keys are surfaced (shop_name, address, phone, default_tax_bps, currency_label, receipt_header/footer/path, printer_path, low_stock_threshold, csv_export_path, business_timezone) — **plus `schema_version`, a migration-internal key, leaking in as an editable row (defect)**. Two section headings only ("Shop settings", "Database"); raw key names; per-row Save (App::save_setting, App.cpp:2758-2786, with int validation for default_tax_bps/low_stock_threshold and timezone validation). No grouping by concern, no descriptions, no currency widget. | settings_page.cpp, App::save_setting/refresh_settings | low risk; the page is a dump — restructuring is presentation | **26.1** (UI-only; includes hiding `schema_version`) |
| 4 | "Tax optional" (earlier) | **Behaviour change (tax engine).** The per-product path already works (zero-rate path tested; DB wins over client). A shop-level off-switch/fallback is a choice between: (a) wire `default_tax_bps` as the rate applied when a product's `tax_rate_bps` = 0, (b) a new `tax_enabled` switch overriding per-product rates, (c) both. Each changes the tax committed on sales. | `SalesRepository::record_sale` tax math (SalesRepository.cpp:137-142) + receipts + tests | wrong tax on the ledger; the acceptance run is the gate | **Tax arc (26.5)** — acceptance re-run required; NOT a UI commit |
| 5 | "Record sale insufficient funds tendered error" | **Two parts.** The guard: correct, tested, CASH-only — `if (in.tendered_amount < grand_total) throw` (SalesRepository.cpp:144-148); CARD/MOBILE_MONEY send tendered=0 and are unchecked (by design). The message: **raw internal string shown to the cashier** — `complete_sale` has no cash pre-check (unlike credit, which has friendly pre-checks at App.cpp:1207-1226), so the catch at App.cpp:1315-1317 does `checkout_message_ = ex.what()` → the cashier sees `record_sale: insufficient cash tendered`. | message mapping in App::complete_sale (display only); guard untouched | none if display-only; touching the guard would need the acceptance run | **26.2** (UI-only message clarity) |
| 6 | "Clear cart or input button not available" | **Present, not clipped, not missing at the shop's size.** "Clear cart" exists (checkout_page.cpp:362-371) beside Complete sale, **disabled when the cart is empty** (`BeginDisabled(app.cart_.empty())`) — an empty cart between sales is exactly when a cashier looks for it, so disabled-state is the likely source of "not available". At the shop's 1440p@100% (Stage 25: scale 1.0) the payment column fits with no scroll; it scrolls internally only at 720p@150% by design (Stage 25-2). What is genuinely missing: **per-field clears for Discount and Tendered** (no clear affordance on either input; barcode/search have Add/Search buttons but no clear). | checkout_page.cpp | none (presentation + one cart-state action) | **26.2** (UI-only: clear-field buttons; Clear-cart state/tooltip) |
| 7 | "Automatic cached search where you type and it shows inventory" | **The cache already exists — UI-only achievable.** Today search is Enter-only (checkout_page.cpp:66-73 → `submit_code`, App.cpp:1130-1163: DB barcode → DB sku → `products_.search(code, 20)` per Enter; no per-keystroke anything). But `app.stock_rows_` (App.cpp:1352-1364, `products_.list_with_stock`) is an **in-memory catalog cache already used by Quick pick** (checkout_page.cpp:108-148) and by Inventory's per-frame display filter (inventory_page.cpp:102-119). Type-ahead = filter `stock_rows_` per keystroke: **zero new repository calls, no schema, no new repository method**. New behaviour: per-keystroke filtering + an eager initial load (existing read). Guardrails (invariants): scanner types fast + Enter — type-ahead must not fire from the barcode field or fight the scanner terminator; header search never steals focus; `stock_dirty_`/`invalidate_catalog` (App.cpp:1098-1104) must keep the cache honest. | checkout_page.cpp, App (search state + initial load) | scanner workflow breakage if type-ahead touches the barcode field; stale matches if dirty flags are missed | **26.2** (UI-only) — with explicit scanner/focus tests; fallback: defer type-ahead, ship the rest |
| 8 | "In dashboard I cannot see the sale numbers of money" | **No code defect found — needs a reproduction from the shop.** The hero KPI row (Gross sales, Transactions, Net receipts, Avg basket — money_buf-formatted money) is **pinned above** the `##dash_grid` bounded child (dashboard_page.cpp:142-185) and visible at every probed size (Stage 25 matrix). The only money inside a scroll region is the Recent sales **Total** column (dashboard_page.cpp:447-494, inside `##dash_grid`). If the ask is **sale numbers by category**, that is the deferred category rollup — it needs a new read-only `ReportsRepository` rollup-by-category method (ui-plan.md records it as a deferred repository pass; do **not** add a repository method in a UI-only pass). | nothing until the user says which number they meant | planning a fix for a non-bug | **Stop-and-report (§2.2)** — answer before planning |
| 9 | "I want graphs in Reports … they were there maybe clipped because the auto-scroll function is removed" | **New feature, not a regression.** Git-proven: `git log -S "AddRectFilled"/"graph"/"DrawList" -- src/ui/pages/reports_page.cpp` → **zero commits ever contained graph code**; graph code exists only in `dashboard_page.cpp` since `e72d7c8` (1x-theme-4). Stage 24's reports change (972e953→2c5b36d) was layout rearrangement only — no sections removed. Reports today (reports_page.cpp, 200 lines): toolbar + 4 KPI cards + Cash view/Tender breakdown \| Export/By cashier. The 14-day **sales** series exists as a read (`daily_summary_range`, the dashboard's chart source) — a Reports chart reusing it is **UI-only**; a 14-day **earnings/profit** series would need a per-day profit read (COGS per day) — that would be a new repository method (deferred-pass class). | reports_page.cpp (+ App data sharing); dashboard read reused | none if reusing the existing read; a new repository method turns it into a repository change | **26.3** (UI-only for the sales chart; profit series = separate line if wanted) |
| 10 | "Customers should have accounts with points, credit, credit-risk validation" | **Stage 27 arc — schema + ledger, the big one.** Credit **exists** (Stage 16): `customers.credit_limit_cents` (Migration.cpp:296-305), append-only `customer_ledger` (CHARGE/PAYMENT, balance = SUM, :307-315), `sales.credit_customer_id` (:335), commit-time check in `record_sale` (SalesRepository.cpp:263-291: unknown/inactive/limit-0/over-limit, exact strings quoted in §3.4), payments + reversals in `CustomerRepository` (CustomerRepository.cpp:183-313). **Points/loyalty: zero hits repo-wide** (no table, no column, no code). **Credit risk: zero hits.** No due dates exist on sales/ledger (only `due_reminders.due_date`, a separate unlinked table). Debt **age** is computable today from `customer_ledger.created_at` (no schema change). Points need a **new ledger** (a separate points table is cleaner than widening the `customer_ledger` kind CHECK). Credit-risk enforcement touches `record_sale` (the commit-time check) = ledger change. | new table(s) + `record_sale` + customers page + checkout credit combo | the ledger and the acceptance run; a wrong policy blocks legitimate sales or allows bad debt | **Stage 27** — policy first (§4), then schema, then code; acceptance re-run |
| 11 | "Customers page revisit" | **Split.** Present today (customers_page.cpp): list (Customer/Phone/Credit limit/Balance/Edit), manager-gated create/edit modal (Name/Phone/Credit limit (cents)/Notes), Account section with a **balance-only** line (:131-136), Record payment (manager + balance>0 gated), ledger table (When/Kind/Sale/Amount/Reversed/Reverse), Reverse-payment section with confirm. Missing for an account view: limit + **available** in the header (data exists: `balance_cents`, `credit_limit_cents`), risk status (needs the Stage 27 policy), points balance (needs Stage 27). | customers_page.cpp | low for the header enrichment; risk/points ride with the policy | **Stage 27** (the account view is its deliverable; header enrichment is not split out) |
| 12 | "Tables are stiff hard tables and tiny — standard business UI/UX" | **UI-only, one helper + a page sweep.** Current standard: `tok::table_row_height = 32.0f` "compact data-grid row" (ui_common.h:115), `kSmartTableFlags = Borders\|RowBg\|SizingStretchProp\|ScrollY` (:227-234), `smart_table_height(rows, compact, reserve)` with reserve ≤60% clamp (:262-273). Column widths are per-page mixes of fixed px + stretch weights (inventory 96/1.8/106/1.3/52/88/136/186; sales 2.0/150/110/110/120/70; cart 3.0/150/100/100/78). Numeric alignment helpers exist (`right_text`, `numeric_text`). The ask = a written standard (row height, header style, zebra — RowBg already on, numeric alignment, min widths, narrow-screen overflow, empty state — `empty_state` exists) applied through the helper, then swept across ~15 table pages. | ui_common.h + every table page (inventory, sales, customers, reports, payments, expenses, POs, bills, transfers, users, import, activity, reminders, settings, checkout cart/post-sale) | a page-wide layout regression — the 720p/1080p/1440p × 1.0/1.5 probe is the gate; `table_row_height` changes move every `smart_table_height` reserve | **26.4** (UI-only; probe-gated) |

**New items the classification discovered (not in the original list):**

- **`schema_version` leaks into Settings** as an editable row (Migration.cpp:718 → `all()` → settings_page dump). Small defect; fixed in 26.1.
- **Raw exception strings as cashier-facing messages** is a pattern, not just the cash guard: any `record_sale` throw that slips past the UI pre-checks (e.g. a stale-balance credit refusal, "product not found or inactive" if a product is edited mid-cart) shows `record_sale: …` verbatim (App.cpp:1315-1317). 26.2 maps the known strings.
- **`default_tax_bps` dead setting** (1a) — either wire it (tax arc) or hide it from Settings until wired (26.1 interim). Both are honest; shipping it as-is is not.
- **Money-input units decision** (1b) — cents-vs-major-units is a product decision the shop should make explicitly.

---

## 2 — Stop-and-report findings

These are the items that must be answered before further planning. Each was checked against code and git history.

### 2.1 Tax/total math: NO wrong number found — the path is consistent

- **Preview == recorded, identical algorithm.** `App::compute_totals` (App.cpp:1321-1347): subtotal = Σ unit_price×qty; discount clamped to [0, subtotal]; proportional per-line discount allocation, **last line absorbs the integer remainder**; `t.tax += (line_total × bps) / 10000` (truncated per line); grand = subtotal − discount + tax. `SalesRepository::record_sale` (SalesRepository.cpp:94-148): resolves price/tax from the **DB** (client values overwritten, :107-108), same allocation (:122-132), same per-line tax (:137-139), same grand (:142). The UI comment "identical algorithm" (App.cpp:1242) is accurate.
- **Display never shows raw minor units.** `format_money_into` (Currency.h:19-49) writes `%s%llu.%02u` — always 2 decimals; the Tax line (checkout_page.cpp:291), post-sale Tax (:432), and every money cell use it. Receipts add the currency label via `money(…, currency_label)` (ReceiptFormatter.cpp:81,111); the PDF tax breakdown uses the same per-line formula (ReceiptFormatter.cpp:45-53).
- **Therefore "automatic tax and it's in cents" is not an incident.** It resolves to: the dead `default_tax_bps` (1a — a missing behaviour, the real finding), the raw-cent **input** labels (1b — a UX decision), and correct-but-unfamiliar bps/percent inputs (documented in the product form). No receipt number is wrong; nothing to halt the UI work for.

### 2.2 Dashboard money numbers: present and pinned — reproduction needed

The four hero KPI cards (Gross sales, Transactions, Net receipts, Avg basket) are money-formatted and pinned **above** the scrolling `##dash_grid` (dashboard_page.cpp:142-185); Stage 25's probe confirms visibility at all five sizes × two scales. The only money inside a scroll region is the Recent sales Total column (:447-494). **Question for the shop:** which number was missing — a hero KPI (then: which build? the shop runs `ba41da40…` = tip `5ffe1d5`, which contains all of this), the Recent sales totals, or **sale numbers by category** (the deferred rollup — a repository method, not UI)? Until answered, 26.3 carries no dashboard fix.

### 2.3 Reports graph: never existed — not a Stage 24 regression

`git log -S` across the full history of `reports_page.cpp` (17b5c00 → fe5064d → 972e953 → b6b1582 → 2c5b36d → 5ffe1d5) finds **no graph/draw-list code ever**. Stage 24's change was a two-column rearrangement (ScrollMax.y 611 → 0 because the content now fits, not because anything was hidden). The 14-day chart lives on the Dashboard (since `e72d7c8`, theme-4). **Verdict:** a Reports graph is a new feature (26.3), reusing the dashboard's `daily_summary_range` read for the sales series; a per-day **earnings** series would need a new repository read (separate line).

### 2.4 Clear cart: present; the real gaps are per-field clears and the disabled state

checkout_page.cpp:362-371 — the button exists next to Complete sale, disabled only when the cart is empty. Not clipped at the shop's 1440p@100% (the payment column fits; internal scroll only at 720p@150% by design). Genuinely missing: clear buttons for **Discount** and **Tendered** inputs. 26.2 adds them; no "missing feature" claim needed for Clear cart itself.

### 2.5 The one true cashier-facing message defect

`record_sale: insufficient cash tendered` (SalesRepository.cpp:146) reaches the cashier verbatim via `checkout_message_ = ex.what()` (App.cpp:1317) because `complete_sale` pre-checks credit (App.cpp:1207-1226) but **not cash tendered**. The guard is correct and tested; the message is an internal string. 26.2 fixes the presentation (friendly mapping, e.g. "Tendered is below the total — the sale was not recorded"), guard untouched.

---

## 3 — Credit facts Stage 27 builds on (evidence for the policy questions)

### 3.1 What exists today

- `customers`: id, name, phone, notes, `credit_limit_cents INTEGER NOT NULL DEFAULT 0 CHECK (>= 0)`, `is_active`, created_at (Migration.cpp:296-305). Limit 0 = "no credit allowed" (comment :287-288).
- `customer_ledger`: append-only; `amount_cents CHECK (<> 0)`, `kind CHECK IN ('CHARGE','PAYMENT')`, sale_id nullable, user_id, created_at (:307-315). Balance = `SUM(amount_cents)` (CustomerRepository.cpp:372); never stored.
- `sales.credit_customer_id` (nullable, v10 :335); an on-account sale keeps tender_type 'CASH' (UI-only tender "On account", checkout_page.cpp:20-24; receipt labels it "ON ACCOUNT", App.cpp:1254).
- Credit sale: `customer_ledger` CHARGE = grand_total, sale_id set; **no `payments` row** (SalesRepository.cpp:304-312; comment :260-262). Credit payment: ledger PAYMENT = −amount, sale_id NULL, plus a `payments` row with `customer_payment_id` → ledger id (CustomerRepository.cpp:204-220). Payment reversal: shared `reversals` row + compensating CHARGE (:260-313).
- Commit-time credit check (SalesRepository.cpp:263-291), exact refusals: `record_sale: unknown customer id=N` / `record_sale: customer is inactive` / `record_sale: credit limit exceeded (limit is 0: no credit allowed)` / `record_sale: credit limit exceeded (balance B + charge C > limit L)`. UI pre-checks mirror the last two friendly (App.cpp:1211-1226).
- Checkout credit UI: tender "On account" → customer combo → "Balance X of limit Y" hint (checkout_page.cpp:324-350).
- `ReportsRepository::credit_sales_summary` (ReportsRepository.cpp:344-358): COUNT + SUM(grand_total) of COMPLETED credit sales in the business-day window; feeds the dashboard (`dash_credit_`, App.cpp:1657).

### 3.2 What does NOT exist

- **Points/loyalty: zero hits repo-wide** (no table, column, code — every "points" hit is "basis points"/"endpoints"/"codepoints").
- **Credit risk: zero hits.** No risk field, no score, no hold flag.
- **No due dates** on sales or ledger (the only `due_date` column is `due_reminders.due_date`, a separate unlinked table, Migration.cpp:62-77).
- **No age-of-debt computation** anywhere — though `customer_ledger.created_at` makes it computable without schema change.

### 3.3 Policy options for credit-risk validation (write the policy, then the schema)

- **Option 1 — limit + balance (exists today).** Blocks when balance + charge > limit or limit = 0. No new schema. Weakest: never looks at *when* debts were incurred.
- **Option 2 — + overdue gating.** Needs due dates on credit sales (schema: `sales.due_date` or a ledger due-date column) + a rule ("no credit while any charge is past due"). Schema change + backfill decision for existing charges.
- **Option 3 — + debt age.** Oldest unpaid CHARGE age from `customer_ledger.created_at` (no schema change). Rule example: "no credit while any charge is > N days old and unpaid". Needs N and an allocation rule (which charges count as unpaid — FIFO against payments?).
- **Option 4 — + manual credit hold.** `customers.credit_hold` flag (schema) + manager-set, audit-logged (the settings/audit pattern exists). Complements 1-3.
- **Not an option (recommended against) — a score.** No data to score on yet (no history of on-time credit repayment is tracked; payments have no link to the charges they settle).

### 3.4 Policy questions that must be answered before Stage 27 is scoped

1. **What blocks a credit sale?** Option 1 only, or 1 + one of {overdue (2), age (3), hold flag (4)}? (Age is the only one needing no schema change.)
2. **Unpaid-charge allocation for age/overdue:** FIFO (oldest charges settled first by payments)? Needed for any rule that looks at *which* charges are outstanding.
3. **Override:** can a Manager override a credit refusal, and is the override audited? Or hard block?
4. **Points accrual rule:** per sale (on what amount — grand total? net of tax? do credit sales accrue at charge time or only when paid?), per unit, or a rate (1 point per KES X)? Accrual at commit time = ledger write inside `record_sale` (acceptance-relevant).
5. **Points redemption:** where (checkout as a tender/discount? customers page?), value per point, redeemable against credit charges or only cash sales?
6. **Points storage:** separate points ledger table (recommended — keeps `customer_ledger` kind CHECK untouched) vs widening the CHECK ('REDEEM'/'ADJUST')? Schema decision with migration consequences.
7. **Expiry/inactivity:** do points expire? Does credit debt age out or escalate?
8. **Limit governance:** manager-set only (today) — keep? Audit limit changes (the audit/outbox pattern exists)?
9. **Account view contents:** balance, limit, available, risk status, points balance, ledger — confirm the header fields and whether the ledger gains a running-balance column.

Until 1, 4, 5, 6 are answered, Stage 27 cannot be scoped beyond "schema v-next candidate". **Do not write a table before the policy is written.**

---

## 4 — The delivery plan: stages, not chunks

Order rationale: the UI stages (26.1-26.4) are independent of each other and of the tax arc; 26.5 is the tag gate; 27 is its own arc after the tag decision. Each stage states its acceptance-run flag explicitly.

### 26.1 — Settings revisit + currency widget + tax-clarity labels · UI-only · **can be done without the acceptance run**

- **Changes:** settings_page.cpp regrouped by concern (Shop / Receipt / Hardware / Inventory / System) with friendly labels + descriptions; **hide `schema_version`** from the dump (or filter in `all()`/the page); `currency_label` gets a labelled row with a live money preview (thread the label into a preview only — full `money_buf` symbol threading optional, mechanical); `default_tax_bps` gets an honest interim treatment (either hide until wired, or label "not yet applied"); product-form tax hints reviewed ("Tax bps — 1500 = 15%" stays).
- **Touches:** settings_page.cpp, App::save_setting/refresh_settings, (optionally) ui_common preview helper. No schema, no ledger, no repository change (currency_label already exists and is wired).
- **Breaks if wrong:** nothing structural; a wrong grouping is a usability regression only.
- **Re-freezes:** the Settings page layout; the settings-row filter list.
- **Acceptance run:** not required (no behaviour, no money path). Probe: settings page at 720p/1080p/1440p × 1.0/1.5 as usual.

### 26.2 — Checkout and search · UI-only · **can be done without the acceptance run**

- **Changes:** (a) friendly mapping of known `record_sale` refusals to cashier sentences (insufficient cash tendered; credit refusals that slip past pre-checks; product-not-found/inactive mid-cart) — guard untouched, `ex.what()` kept for the log only; (b) clear-field buttons for Discount and Tendered; Clear-cart state clarified (it is disabled only when the cart is empty — tooltip or always-enabled no-op); (c) **type-ahead over the existing `stock_rows_` cache** on the search box only (never the barcode field — scanner invariant), with an eager initial catalog load via the existing `list_with_stock` read, dirty-flag honest via `invalidate_catalog`; (d) the money-input units decision **if** the shop chooses major units — otherwise relabel only ("Discount (cents)" → clearer hint) and record the decision.
- **Touches:** checkout_page.cpp, App (search state, message mapping, initial load). No schema, no repository method, no money math.
- **Breaks if wrong:** scanner workflow (if type-ahead touches the barcode field); stale matches (if dirty flags missed); mis-parse (only if major-unit input is chosen — then tests are mandatory).
- **Re-freezes:** the checkout search interaction; the cashier message strings.
- **Acceptance run:** not required **provided the money math and `record_sale` are untouched** (message mapping is display-only). Type-ahead needs its own scanner/focus tests (invariants: Enter = scanner terminator; header search never steals focus) + a checkout probe at 3 sizes × 2 scales. **If** major-unit input is chosen, this becomes a money-path change → acceptance re-run required (do not bundle it silently).

### 26.3 — Reports chart (+ dashboard follow-up only if §2.2 is answered) · UI-only · **can be done without the acceptance run**

- **Changes:** a 14-day sales chart on Reports reusing the dashboard's `daily_summary_range` read (existing ReportsRepository method; App shares the data — no new repository method). Optional: earnings/profit series **only if** a per-day profit read is added — that is a repository method (deferred-pass class) and leaves this stage. Dashboard: **no fix planned** — §2.2 found no defect; if the shop's reproduction names a real gap, it gets its own line (category rollup = deferred repository pass).
- **Touches:** reports_page.cpp, App data sharing. No schema, no ledger.
- **Breaks if wrong:** a new repository method sneaked in without the deferred-pass discipline; a chart that breaks the no-page-scroll rule (bounded child required — Stage 24 pattern).
- **Re-freezes:** the Reports page layout (bounded-child addition).
- **Acceptance run:** not required. Probe: Reports at 720p/1080p/1440p × 1.0/1.5 (Stage 25 already bounds Reports at 1.5 on short viewports — the chart must live inside that bound).

### 26.4 — Table design standard · UI-only · **can be done without the acceptance run**

- **Changes:** write the standard first (row height — decide 32 → 36/38/40; header style; zebra via existing RowBg; numeric right-alignment via `right_text`/`numeric_text`; column min-widths; narrow-screen overflow pattern; empty state via `empty_state`), apply through `ui_common.h` (tok + kSmartTableFlags + smart_table_height), then sweep every table page (~15 files). One helper change + sweep, not per-page improvisation.
- **Touches:** ui_common.h + all table pages. No schema, no ledger.
- **Breaks if wrong:** a page-wide layout regression — `table_row_height` moves every `smart_table_height` reserve; the **probe at 3 sizes × 2 scales is the gate** (all 20 pages pageScroll=0, reachable=yes, as Stage 25 proved).
- **Re-freezes:** the table standard (design-system MASTER.md update); every table page layout.
- **Acceptance run:** not required. This is the largest UI sweep — budget a full window; it is the stage most likely to need two.

### 26.5 — Tax arc: optional tax + VAT receipt fields + KES · **ledger behaviour — requires the acceptance run re-run before it ships**

This is the arc `release-criteria.md` already ties the v1.0.0 tag to ("Tag deferred for Stage 26 tax changes: KES / optional tax / VAT-number receipt fields"). It cannot be a 26.x UI commit.

- **Changes:** (a) **optional tax** — decide 1a/4: wire `default_tax_bps` as the fallback for zero-rate products, or add a `tax_enabled` shop switch, or both (policy decision, documented); (b) **VAT-number receipt fields** — a `vat_number` (and possibly TIN/phone) shop setting rendered on receipts: this **changes `src/hardware` receipt bytes** (format_receipt_text/escpos/pdf) — the byte-identical freeze is broken deliberately, in-stage, with `stage35_pdf_receipt` + formatter tests updated in the same commit; (c) **KES** — currency_label default for the shop (a settings value; the seed is INSERT OR IGNORE so existing shops keep '$' until changed — set it in Settings or migrate the default knowingly).
- **Touches:** SalesRepository (tax math if wired), SettingsRepository/ShopSettings (new/used keys), src/hardware ReceiptFormatter/ReceiptPdf (byte change), receipt tests, stage35. Schema: none strictly required (settings keys), unless a `tax_enabled` key is added (still no table change).
- **Breaks if wrong:** wrong tax on the ledger (the acceptance run is the gate); receipt-byte drift breaking stage35 or the hardware runbook.
- **Re-freezes:** receipt bytes (new baseline), the tax behaviour, the frozen-binary hashes (new Debug+Release builds after 33/33).
- **Acceptance run:** **required before it ships** — this is the stage the acceptance run exists for. Also re-runs the hardware counter checklist if the receipt layout changed. **Not a five-hour-window stage.**

### 27 — Customer accounts and credit risk · schema + ledger arc · **requires the acceptance run re-run before it ships**

- **Precondition:** the §3.4 policy questions answered (what blocks a credit sale; points accrual/redemption rules; points storage). Policy written first, then schema.
- **Changes (shape, pending policy):** schema v-next — a points ledger table (recommended: separate table, keeps `customer_ledger` kind CHECK untouched), possibly `customers.credit_hold`, possibly due dates if overdue policy is chosen; `record_sale` commit-time credit-policy enforcement (ledger change); points accrual write at commit (ledger change); customers-page account view (header: balance/limit/available/risk/points; ledger gains running balance if policy says); checkout credit combo shows risk status; credit-risk documentation in the demo-seed style ("what risk means" written down).
- **Touches:** schema/migrations, SalesRepository, CustomerRepository, customers_page, checkout_page, ReportsRepository (credit summaries if extended), tests (stage13 credit family extended).
- **Breaks if wrong:** the ledger (credit balances, points), the acceptance run, existing credit tests.
- **Re-freezes:** schema version, the credit policy, the acceptance baseline.
- **Acceptance run:** **required.** Not bundled with 26.x; not a five-hour-window stage.

### Deferred — explicitly named

The ten from `plan/next-decision.md` (B3 fractional units, B2 per-location cost, reversal-store unification, C6 multi-location UI, A2 hold/park, Option B seam split, C7 stronger hashing, C8 settings audit detail, demo-seed removal, dashboard category rollup) **plus** the classification's discoveries:

- **Category rollup on the dashboard** (already #10; needs the new read-only ReportsRepository method — the §2.2 answer may revive it, still a repository pass).
- **Major-unit money input** (1b decision — deferred unless the shop chooses it; if chosen, it gets its own stage with parse tests, not a 26.x bundle).
- **14-day earnings/profit chart on Reports** (needs a per-day profit repository read — deferred-pass class).
- **Type-ahead fallback**: if the scanner/focus guardrails in 26.2(c) prove heavy, type-ahead defers and the rest of 26.2 ships.
- Everything from `repo-assessment-report.md`'s follow-up checklist (push hygiene) — tracked there, not here.

---

## 5 — What fits the next five-hour window

| Stage | Window fit | Why |
|---|---|---|
| 26.1 Settings revisit + currency | **Fits** | One page + save routing; no money path; probe only. |
| 26.2 Checkout + search | **Fits, minus type-ahead** | Message mapping + clear buttons are small; type-ahead is the risky third — scope it out of the first window if the scanner tests aren't ready. |
| 26.3 Reports chart | **Fits** (sales series only) | One page, existing read, bounded child. Profit series does not fit (repository method). |
| 26.4 Table standard | **Borderline — plan two windows** | Helper change is small; the ~15-page sweep + full probe matrix is the bulk. |
| 26.5 Tax arc | **Does not fit** | Ledger behaviour + src/hardware byte change + acceptance re-run + new frozen binaries. |
| 27 Credit/points | **Does not fit** | Policy first, then schema v-next + ledger + acceptance re-run. |

Recommended first window: **26.1**, then **26.2 (without type-ahead)** if a second window follows. 26.5 should be scheduled against the tag decision — it is the gate `release-criteria.md` names.

---

## 6 — Document gaps found during the assessment

- **`release-note-v1.0.0-proposed.md` is missing** from the tree and from all 67 commits (grep-verified; Stage 25 report confirms). `pre-ship-checklist.md` references it ×4. Its content (the "printer-untested" sentence + the ten deferred items) survives only via `pre-ship-checklist.md` §E and `plan/next-decision.md`. `repo-assessment-report.md` already carries the fix recommendation (create the note or fold the deferred list + printer sentence into README before push). Not a Stage 26 blocker; listed so the plan does not assume the file exists.
- **`ui-1x-scope.md` is absent**; `plan/next-decision.md` reconstructs 1.x scope (1x-1 checkout direct quantity entry; 1x-1 inventory filters). The 1x-1 items remain deferred (they are not in this prompt's list).

---

## 7 — Relationship to the push assessment

- `repo-assessment-report.md` (untracked, on disk, complete) is the **push** job: verdict **NO-GO until** the six tracked run-logs + `reports/` are purged from history (filter-repo, Option A in its §5) and the README local paths are genericised; no remote exists yet; tag v1.0.0 deferred for the Stage 26 tax changes. It ran against tip `cdf9422` with a clean tree.
- **This** document (`stage-26-assessment.md`) is the **product** job: classification + stage plan. The two are independent and stay separate; neither blocks the other. The push assessment already ran (its file exists); the push itself is a later, separate job (purge sequence → `remote add` → untagged push).
- Working-tree note: `hermes_tools/pos_hermes_tools.py` carries a one-line uncommitted change predating this stage (whitespace-only — a trailing space on App-side `_DAY_RANGE` string concatenation; safe to revert or commit, unrelated to this stage); `repo-assessment-report.md` and this file are untracked documents.

---

## 8 — Confirmations

- **No code written. No commit. No push. No tag.** This stage is documents only.
- The file state won over the prompt everywhere (e.g. the release note's absence, the Reports-graph regression claim, the Clear-cart claim).
- Next action belongs to the shop: answer §2.2 (which dashboard number), §3.4 (credit/points policy), and the 1b money-input decision — then 26.1 can start in the next agent window.