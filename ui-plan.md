# UI plan (Stage 21 / 1x-theme)

Status at the close-out commit: light SaaS direction landed in `src/ui/` over
six sub-stages (`850cc09`, `50896f4`, `332fecc`, `e72d7c8`, `514299a`,
`78691e9`), followed by the date-boundary test fix.

## 26.2b — remaining KSh inputs (named follow-up, not yet built)

The KSh major-unit boundary (26.2) covers Checkout (discount, tendered), the
Customers page (credit limit, payment, reversal). These money inputs **still
take raw cents** and are a separate UI-boundary pass, deliberately not bundled:

- `money_forms.cpp`: payment / expense / reminder "Amount (cents)".
- `supplier_bills_page.cpp`: "Total (cents)" / "amount (cents)".

Same `ui::major_to_cents` boundary and parse rules, per-path App guards, and
their own tests (the payment/expense/bill paths each have coverage). A reader
who opens Payments and sees "Amount (cents)" while Checkout says KSh: this is
scoped, not half-done.

## 26.1 TODO — dead setting

`default_tax_bps` is seeded, whitelisted and validated but consumed nowhere in
the sales path (Stage 26 assessment, §1 item 1a). 26.1 shows it read-only in
Settings (System section) instead of removing it. Wiring it — a shop-level
fallback for zero-rate products, a `tax_enabled` switch, or both — is part of
the 26.5 tax arc; do not wire a new tax default in a UI-only pass.

## Direction

Light analytics-dashboard aesthetic (CapturePOS/HALO LAB reference): canvas
`#F7F8FA`, white `#FFFFFF` surfaces, `#E3E2E9` dividers, `#1A55FF` blue accent,
`#0F172A` dark text, slim 72 px icon rail, 56 px top header bar, status dots,
compact horizontal bars, tabular numerics.

All tokens live in `namespace pos::ui::ui::tok` in `src/ui/ui_common.h`. The
light palette deliberately overrides `design-system/electrical-pos/MASTER.md`
(dark), per the 1x-theme scope.

## Deferred — repository pass (NOT in the UI freeze)

- **Category breakdown on Dashboard.** The Dashboard needs a read-only
  `ReportsRepository` rollup by category over a window — a repository change,
  deferred to the first post-theme repository pass. The Dashboard currently
  shows tender mix and top items instead. Do not add the repository method in
  a UI-only pass.
- Any new read-only aggregate beyond the existing `daily_summary`,
  `daily_summary_range`, `tender_breakdown(_range)`, `day_receipts(_range)`,
  `profit_summary(_range)`, `low_stock`, `top_items`, `credit_sales_summary`,
  `per_cashier_range`, `list_sales`, `sale_lines`, `receipt_for_sale`.

## Status dot mapping (explicit table)

`pos::ui::ui::sale_status_color()` in `src/ui/ui_common.h` maps sale-row
statuses for the Dashboard "Recent sales" list and the Completed-sales listing.
Every status value the code can produce for those lists:

| Table / column | Values the schema/code can produce | Dot color (token) |
|---|---|---|
| `sales.status` | `COMPLETED` (schema CHECK) | `tok::success` (#16A34A) |
| `sales.status` | `VOIDED` (schema CHECK, set by `void_sale`) | `tok::error` (#DC2626) |
| `sales.status` | `REFUNDED` | **not produced by the schema or code** — `sale_status_color()` maps it to `tok::neutral` (#65708D) for forward-compatibility only |
| anything else | (defensive default) | `tok::neutral` (#65708D) |

The schema CHECK on `sales.status` is `IN ('COMPLETED','VOIDED')`; no
migration adds other values and Stage 17c's supplier-bill work added statuses
only to its own tables (below), not to `sales`. **No status can appear on a
sale row without a dot mapping.**

Other status-bearing lists (not using `StatusDot` today, they render
`state_badge` text pills — no dot gap):

| Table | Values | Badge color |
|---|---|---|
| `purchase_orders.status` | `DRAFT`, `SENT`, `RECEIVED`, `CANCELLED` | warning / info / success / text_dim |
| `supplier_bills.status` | `OPEN`, `PAID`, `CANCELLED` | warning / success / text_dim |
| `due_reminders.status` | `PENDING`, `OVERDUE`, `PAID` | warning / error / success |

## Shell / navigation decisions

- `draw_nav_rail()` is a slim icon rail with in-tree draw-list glyphs (no icon
  font dependency); tooltips carry the page name; group dividers preserved;
  manager-only entries keep `BeginDisabled(!manager)`; PIN-change lock still
  disables the rail and routes to My Account.
- `draw_header_bar()` replaces the old ImGui menu bar: page title, header
  search on Checkout/Inventory/Sales only (existing actions; plain InputText,
  no `SetKeyboardFocusHere` so the scanner field keeps focus), session control
  (`Sign out` -> existing `sign_out()`).
- Post-sale panel: cart clears on completion; the panel persists until
  `New sale`; actions reuse `print_last_receipt()`.
- Completed-sales listing lives on the existing `Sales / Void` page (no new
  `PageId`).

## Still deferred (absent by design)

C6 multi-location UI, A2 hold/park, Option B seam split, B2/B3/C7/C8.
