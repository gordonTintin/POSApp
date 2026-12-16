# UI design review (Stage 21 close-out)

Derived from the theme pass (commits `850cc09`..`78691e9`) and the greps run
during it; there was no earlier ui-design-review.md in the tree, so this file
records the actual divergence list found.

## Divergences found and resolved

### Hardcoded heights -> tokens (`src/ui/ui_common.h`, `namespace tok`)

Before: tables/pickers used raw literals scattered across pages. After:

| Page | What | Literal | Token |
|---|---|---|---|
| Activity Log | `##audit` ScrollY | 420 | `scroll_rows_xl` |
| Bulk Import | `##import_preview` ScrollY | 360 | `scroll_rows_lg` |
| Checkout | `##cart` ScrollY | 300 | `scroll_rows_md` |
| Checkout | `##search_results` child | 108 | `pane_picker_h` |
| Checkout | `##receipt` preview child | 200 | `pane_receipt_h` |
| Customers | `##customers` ScrollY | 240 | `scroll_rows_sm` |
| Due Reminders | `##reminders` ScrollY | 340 | `scroll_rows_lg` |
| Expenses | `##expenses` ScrollY | 300 | `scroll_rows_md` |
| Inventory | `##stock` ScrollY | 340 | `scroll_rows_lg` |
| Payments | `##payments` ScrollY | 360 | `scroll_rows_lg` |
| Purchase Orders | `##po_list` ScrollY | 240 | `scroll_rows_sm` |
| Sales | `##sales` ScrollY | 280 | `scroll_rows_md` |
| Sales | `##sales_receipt` preview child | 220 | `pane_receipt_h` |
| Supplier Bills | `##bills` ScrollY | 240 | `scroll_rows_sm` |
| Transfers | `##transfers` ScrollY | 300 | `scroll_rows_md` |
| Users | `##users` ScrollY | 300 | `scroll_rows_md` |
| Login | card vertical centering estimate | 430.0f | `login_card_h` |
| `main.cpp` | `glClearColor` (#020617 dark) | — | `tok::bg` |

(Note: the first theme-6 pass missed Payments and Purchase Orders; both were
swept in the close-out commit.)

### Action-bar / shell position drift

- ImGui `BeginMenuBar` removed from `draw_shell()`; replaced by
  `draw_header_bar()` (56 px, `tok::header_height`): page title, header search
  (Checkout / Inventory / Sales only), session control (`username`, role
  badge, `Sign out`).
- Left rail narrowed 210 -> 72 px (`tok::rail_width`), in-tree draw-list
  glyphs, active background + 3 px left indicator bar in `tok::accent`, hover
  tooltip with page name; group dividers preserve the seven original groups;
  manager-only entries keep `BeginDisabled(!manager)`; PIN-change lock still
  disables the rail and routes to My Account.
- Page content region padding is `tok::space_xl` x `tok::space_lg`.

### Wording consistency

- Reversals read "Reverse" on Customers, Expenses, Payments and Supplier
  Bills; confirm action labels unchanged (per the per-dialog confirm seam).
- Footer timestamp label explicitly says UTC (`Data as of HH:MM:SSZ  (UTC)`).
- Inventory: stock reads `On hand: N · Reorder: M` (+ tooltip); placeholders
  `Uncategorized`, `No specs`, `No supplier`; adjustment reference hint
  `Reference (e.g. PO-123 or GRN-9)`.

### Inventory table widths (1280x800, no horizontal overflow)

SKU 110->96, Category 120->106, Unit 60->52, Price 100->88, Stock 120->136,
Actions 78->186 (fixed), Name stretch 2.0->1.8, Spec stretch 1.6->1.3.

## Known open items (not UI-only)

- Dashboard category breakdown needs a read-only `ReportsRepository` rollup by
  category over a window — deferred to the first post-theme repository pass.
- Status dots exist for sale statuses only (`COMPLETED` -> success, `VOIDED` ->
  error, unknown/`REFUNDED` -> neutral; see `ui-plan.md`). Other lists
  (purchase orders, supplier bills, due reminders) use text `state_badge`
  pills, not dots — no gap.
- Tests that query "today" must use the business-day boundary
  (`today_business_date(business_timezone())`), not UTC `iso_today()`; the
  close-out commit fixed the five that did not.

## Verification seam

- Headless per-page render probe (`out/build/probe/`, gitignored) renders all
  20 pages at 1280x800 and asserts draw geometry with no ImGui assertion.
- `stage25_confirmations`, `stage26_hotkeys`, `stage32_acceptance_run`,
  `stage35_pdf_receipt` must stay green in Debug and Release.
