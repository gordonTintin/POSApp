# Stage 26 Part A+B report — Settings revisit + Checkout/messages/clears/type-ahead/KSh

**Date:** 2026-12-17 · **Tip after this stage:** `40da09d` (Stage 26.2) over `c674f12` (Stage 26.1) over `0836c32` (docs) over squashed root `fa41ea7`.
**Scope:** `src/ui/` + one documented hotkey-test literal. **No schema, no repository, no new dependency.** `git diff fa41ea7..40da09d -- src/db src/core src/hardware schema.sql` is empty.

## Gates (both commits, final binaries)

| Gate | Result |
|---|---|
| Debug + Release build | 0 warnings, 0 errors |
| CTest (Debug / Release) | 33/33 / 33/33 |
| `git diff src/hardware/` | empty (receipt bytes unchanged) |
| `stage35_pdf_receipt` | green (in CTest, both configs) |
| Console probe | clean — zero "conflicting ID" / "Programmer error" lines |
| Layout probe (5 sizes × 2 scales) | all pages reachable, `##page_content` ScrollMax.y = 0, modals inside viewport at 1280×720 / 1280×800 both scales |
| Type-ahead probe | green (below) |
| Frozen hashes (final, post stale-lib purge) | Debug `d59ac3f5759158b87cfe0ca0c6d3ebf11a47c716df8d7fe3d4b37a40763367bd` / Release `2af4fd3842635a441325ef4fe9422ed8fc65d75292b6441c608ffbaffc42ea5a` (in `stage-20-handoff.md` TIP STATE + `hardware-session-runsheet.md`). The initially recorded Debug `b328f68e…26ba` was linked before the stale CWD-lib purge — see the note below. |

**Build-process note (important for future sessions):** the probe harness links `pos_ui.lib` from the CWD, and two stale in-repo `.lib` copies (from the 12-15 build) were silently linked by the first probe runs — the first "layout OK" results measured the *pre-26.1* binary. The stale CWD libs were deleted; every gate above was re-run and is valid only against the final binaries. Keep `out/build/probe` builds pointed at the config libs, and treat any `*.lib`/`*.obj` at the repo root as throwaways to delete.

## 26.1 — Settings regroup (commit `c674f12`)

### Settings group list (the new page structure)

One table, section rows + data rows (so the page keeps the Stage 24/25 invariant — the page itself never scrolls; the table scrolls inside itself via `smart_table_height`):

| Section | Rows (key → friendly label) |
|---|---|
| Shop | `shop_name` → Shop name · `shop_address` → Shop address · `shop_phone` → Shop phone · **`currency_label` → Currency label** (labeled field, per the 18a single-read rule — the page edits the stored row; `ShopSettings::currency_label()` is the one read path; no second parse added) |
| Receipt | `receipt_header` · `receipt_footer` · `receipt_path` · `receipt_pdf_path` · `printer_path` (raw key names) |
| Business day | `business_timezone` → Business day timezone |
| Inventory | `low_stock_threshold` → Low stock threshold |
| Exports | `csv_export_path` → CSV export path |
| Database (below the table) | Path, **Schema version: N (read-only line, as before)**; `default_tax_bps` deliberately **not listed** (see below) |

- Per-row **Save** kept for every editable row (`app.save_setting(i)`; `set_int` validation for `low_stock_threshold` unchanged in the repository).
- **Currency widget:** the "Currency label" field plus a live preview line: `Currency label is shown on every money value, e.g. KSh 12.34 (currently KSh).` (rendered through `format_money_into`, the same formatter every money display uses).
- **`default_tax_bps` (dead setting) — hidden from the visible list**, per the recommendation recorded in the assessment. It remains seeded in `app_settings` (migration v6, `INSERT OR IGNORE`), whitelisted and validated in `SettingsRepository` (0..10000) so the 26.5 tax arc can wire it without a migration. Dead-setting TODO recorded in `ui-plan.md` (§26.1 TODO — dead setting).
- **`schema_version`**: shown read-only in the Database section (a `Migrator::target_version()` line, as before the regroup) — not an editable settings row.

### Tax-clarity labels (UI side)

- New shared helper `ui::tax_label(bps)` in `ui_common.h`: `0` → **"Zero-rated"**; whole percent → **"VAT 16%"** (1600 bps); decimal → **"VAT 12.5%"** (1250 bps). The "Exempt" case is indistinguishable from zero-rated with the data the catalog carries (both are 0 bps; the catalog's zero-rated fixture — the battery line — uses 0), so 0 shows "Zero-rated".
- Checkout cart: each line's Item cell now shows `SKU · unit · <tax label>` (per-line rate, so a mixed basket shows each line's own label).
- Checkout totals table: the tax row shows the **cart's own rate** via `vat_total_label(cart)` — single-rate cart → "Zero-rated" / "VAT 16%"; mixed-rate cart → "VAT".
- Post-sale panel: the metric row reads **"VAT"**.
- **Receipt side is deliberately NOT changed in 26.1** (the "VAT 16% / Zero-rated / Exempt per line on the receipt" half belongs to the 26.5 tax arc, which may change `src/hardware` receipt bytes and requires the acceptance-run re-run). Gate held: `git diff src/hardware/` empty.

## 26.2 — Checkout (commit `40da09d`)

### Refusal message mapping (before → after)

Site: `App::complete_sale`'s catch (the only place a raw repository string reached the checkout UI; `submit_code`/`add_to_cart` do not catch). **1 caller changed.** Raw string is logged to stderr (`POS: checkout refusal: …`) and **never shown**; unknown exceptions get the generic line. Money in the messages uses the shop's currency label via the same single read path as receipts (`ShopSettings::currency_label()`).

| Repository refusal (raw) | Before (shown to cashier) | After (shown to cashier) |
|---|---|---|
| `record_sale: insufficient cash tendered` | raw string | `Tendered KSh X — total KSh Y — short KSh Z. The sale was not recorded.` (shortfall = grand − tendered) |
| `record_sale: insufficient stock for <sku>` | raw string | `Insufficient stock for <name> — the sale was not recorded. Check the stock in Inventory.` (name resolved from the cart line matching the sku; sku if the line is gone) |
| `record_sale: credit limit exceeded (…)` | raw string | `Credit limit exceeded for <name> — a manager must approve this credit sale.` (name from the selected charge customer) |
| `record_sale: customer is inactive` | raw string | `<name> is inactive — the sale was not recorded.` |
| `record_sale: product not found or inactive: id=N` | raw string | `This product is inactive — the sale was not recorded.` |
| `customer_repository: customer has no outstanding balance` | raw string | `The account has no outstanding balance to pay down.` |
| `customer_repository: payment exceeds the balance (…)` | raw string | `The payment exceeds the account balance.` (also pre-empted: the UI clamps a payment above the balance to the balance) |
| `customer_repository: a reversal reason is required` | raw string | `A reason is required to reverse a payment.` |
| anything else | raw string | `Could not complete the sale — the sale was not recorded.` |

The credit pre-checks inside `complete_sale` (before the repository call) and the "no credit (limit 0)" friendly refusal are unchanged.

### Per-field clears + tooltip

- **Discount** input: label "Discount (KSh)", hint "KSh, e.g. 5.50", per-field **clear button** (resets to `0`), tooltip "Clear the discount".
- **Tendered** input: label "Tendered (KSh)", hint "KSh, e.g. 5.50", per-field **clear button** (empties the field), tooltip "Clear the tendered amount".
- **Clear cart**: tooltip "Clear the cart, search, discount and receipt preview (disabled while the cart is empty)" — the disabled-when-empty state is now explained; it also clears the search buffer (which hides the type-ahead list).
- Existing button IDs, F1/F2/Enter invariants and the confirm seam untouched; the **barcode field and its Enter terminator are untouched**.

### Cached type-ahead (manual search only)

- Per-keystroke filter over the **existing `stock_rows_` cache** (the same in-memory catalog the quick-pick tiles use) — **zero new repository calls**. Added a dirty-flag refresh to the checkout page (the existing `list_with_stock` read, once per navigation — the cache was previously only refreshed from the Inventory page, which left a fresh Checkout sign-in with an empty cache).
- List under the manual search box: `name   [sku]   KSh price   ·  stock N`, capped at 8, active products only, case-insensitive over name/sku/barcode; **empty query hides the list**; selecting a row goes through the existing `add_to_cart` path.
- **Probe result** (`typeahead_probe`, throwaway in `out/build/probe`): 3 catalog rows match "SKU"; active-only holds; empty/whitespace query returns nothing; cap ≤ 8 holds; selecting a match grows the cart by 1 (existing path); `TYPEAHEAD PROBE OK`.

### KSh major-unit inputs (UI boundary only)

**New helpers in `ui_common.h`** (display boundary, no other consumers):

- `ui::major_to_cents(const char*) -> std::optional<int64>` — parse rules, exactly as decided: optional whitespace; digits with **at most one** decimal point and **at most two** decimals; empty → 0 (a valid zero); `5` → 500; `5.5` → 550; `5.05` → 505; `5.555` → **rejected** (no silent truncation); non-digit, negative, double dot → rejected; overflow-guarded so the `×100` can never overflow int64.
- `ui::cents_to_major(int64) -> string` — the display half for prefills: `1234` → "12.34", `1230` → "12.3", `1200` → "12".

**Fields converted** (all at the UI boundary; stored unit stays int64 minor units):

| Field | Where | Guard on bad input |
|---|---|---|
| Discount | checkout (input + preview + `can_complete_sale` + `complete_sale`) | guard blocks sale; message "Enter the discount as KSh with up to two decimals, e.g. 5.50." |
| Tendered | checkout (input + change preview + `can_complete_sale` + `complete_sale`) | guard blocks sale; message "Enter the amount tendered as KSh with up to two decimals, e.g. 5.50." |
| Credit limit | customers form (input; edit prefill now `cents_to_major`) | form refuses save with "Enter the credit limit as KSh … (0 = no credit)." |
| Customer payment | customers page (input) | refuses "Enter the payment amount as KSh …"; amount above the balance is clamped to the balance so the repo's over-balance refusal never surfaces raw |
| Customer payment reversal | customers page (input; the Reverse button now prefills `cents_to_major(remaining)`) | refuses "Enter the reversal amount as KSh …" |

- **No `src/db` change** — the conversion never touches a repository signature; if it ever does, the stop-and-report rule applies. `format_money_into` (always 2 decimals) and every acceptance-run assertion are **unchanged**.
- **Out of scope, named as follow-up 26.2b:** the other raw-cent money inputs (`money_forms.cpp`: payment/expense/reminder "Amount (cents)"; `supplier_bills_page.cpp`: "Total (cents)" / "amount (cents)") still take raw cents. They sit on the payment/expense/bill App paths with their own tests; converting them is a separate UI-boundary pass (**26.2b**), deliberately not bundled into 26.2. Recorded in `ui-plan.md` ("Remaining KSh inputs (26.2b)").
- **Hotkey test literal (the one documented test change) — arithmetic, stated:** `tests/stage26_hotkeys_test.cpp`, "F1: tender below total does nothing" block (~line 142).
  - Sale total: the `line()` helper hardcodes `unit_price = 750` minor, qty 1, `tax_rate_bps = 0` → grand total **750 minor (KSh 7.50)** — unchanged by 26.2.
  - Literal changed: `test_set_tender(0, "500")` → `test_set_tender(0, "5")`. Under KSh parsing `"5"` = **500 minor (KSh 5.00)**.
  - Comparison: **500 minor < 750 minor** → tender below total. The guard's decision is identical to the pre-change intent (500 < 750 in both worlds); the old literal would now parse as KSh 500.00 = 50 000 minor ≥ 750, which would flip the case into a completed sale — hence the change.
  - Assertions (all still present and passing in 33/33): `check(!app.test_can_complete_sale(), "the tender guard refuses tender below the total (button and F1 agree)")` — the below-total **rejection** is still what's asserted; then `check(sale_count(db) == before, …sells nothing)` and `check(app.test_cart_size() == 1, …keeps the cart)`.
  - The sibling "covered total" case uses `"1000"` = 100 000 minor ≥ 750 (still valid, untouched); the `line()` helper's 750-minor price is **not** touched; F2/print/Enter-source tests untouched.

## Policy record (confirmed in tree)

`plan/stage-27-policy.md` is in the tree (added by docs commit `0836c32`) — the authoritative record of the credit/points/money decisions:

- **Credit:** manager decides via the existing confirm-dialog seam; risk is context/record-keeping only (N = **30 days**, chosen as a **constant**; no score invented); no reason-free approval; overrides audited (who, band, balance/available at the moment); cashier cannot approve — manager required, clear message otherwise; history visible on the Customers page + audit log.
- **Points:** separate `customer_points` table, append-only earn rows, **informational only** (not redeemable/spendable/blocking); **1 point per KSh 100** (chosen as a **constant**), on the grand total at commit time (credit and cash); a void reverses the points in the same atomic transaction as the stock restore; **redemption explicitly deferred** — the release note will say so when the 27 arc starts (not yet).
- **Money:** KSh major units at the UI boundary only; stored unit stays int64 minor units; parse rules as above; `currency_label = KSh`; no KRA anywhere; stop-and-report if a repository signature change ever appears (it did not).

## Dashboard revisit — function list collected, NOT built (awaiting review)

From `dashboard_page.cpp` (573 lines): (1) toolbar date/Refresh/Today/Yesterday + error state; (2) hero KPI strip **pinned above** the scroll region — Gross sales (money, delta), Transactions (count, delta), Net receipts (money), Avg basket (money, delta) — **profit KPI absent** (the `profit_summary` read exists but is not displayed); (3) 14-day sales bar graph + hover tooltip + window summary; (4) tender mix (window); (5) best sales days (window, top-5, per-row bars); (6) recent sales (today) with status dots — its **Total column is the money inside the scroll region** (the "cannot see the sale numbers" complaint); (7) tender breakdown (today); (8) low stock; (9) top sellers (today); (10) as-of footer; (11) category rollup **absent** — deferred repository read (`ReportsRepository` rollup-by-category, `ui-plan.md` deferred pass — named, not built).

**One-line revisit decision recorded for review (not built in this prompt):** pin the day's totals row (or move the day's total above the recent-sales list) so the day's money numbers never sit inside the scroll region; optionally add the profit KPI to the hero strip.

## Stop conditions

None triggered. The KSh conversion stayed at the UI boundary (no `src/db` change); the acceptance run was **not** re-run because no repository/tax path was touched — which is the proof the boundary was respected. No tag (tag deferred for the 26.5 tax arc per `release-criteria.md`). `main` is 3 commits ahead of `origin/main` — the push happens from the shop's push session, not here.
