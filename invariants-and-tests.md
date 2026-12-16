# Invariants and tests (standing rules)

## PDF receipt is not hash-stable by construction

`tests/pdf_out/receipt.pdf` is **not hash-stable by construction**: the
receipt embeds the receipt number, which includes the current UTC second
(`RCP-<date>-<HHMMSS>-<seq>`), so the PDF bytes change on every run even when
no code changed. Byte-identity of the receipt renderer is evidenced by
(a) an empty `git diff src/hardware/` and (b) `stage35_pdf_receipt` green —
never by a PDF file hash. The ESC/POS byte tests are the ones that are
byte-identical and must remain so. Do not "fix" the PDF hash by freezing the
clock; the timestamp in the receipt is correct behavior. (Pointer from
`ui-implementation-gates.md`, gate 3.)

## Business-day boundary (Stage 20 / Stage 21 pin)

Every test that queries a repository's single-day functions
(`ReportsRepository::daily_summary`, `daily_summary_range`,
`tender_breakdown(_range)`, `day_receipts(_range)`, `profit_summary(_range)`,
`credit_sales_summary`, `per_cashier_range`, `SalesRepository::list_sales`,
`PaymentRepository::list`, `ExpenseRepository::list`, `DueReminderRepository`)
must pass the **business day** from
`pos::core::today_business_date(ShopSettings(...).business_timezone())`.
`pos::core::iso_today()` is the UTC calendar date and is only correct for raw
SQL whose predicate is explicitly UTC-midnight
(`created_at >= date AND created_at < date+1`). Between 00:00 and 03:00 EAT
(UTC+3) the two dates differ; tests pinned to `iso_today()` fail in that
window and pass otherwise (fixed in `25488d7`). Verify with a non-local `TZ`
(e.g. `TZ=Pacific/Honolulu`) when touching dates.

## Other invariants held since Stage 20

- Money is integer minor units (`*_cents`, `int64_t`) throughout `src/core`,
  `src/db`, `src/hardware`; `src/ui/` formats for display only.
- Authz, audit-log and outbox writes live in the repositories; the UI only
  calls App actions. The per-dialog confirm seam (`ConfirmDialog`) is
  unchanged.
- Hotkeys: Enter is the scanner terminator only; F1/F2 are gated (Checkout
  page, no modal open, no text field focused); header search never steals
  focus.
- `src/hardware/*.escpos` / receipt formatter bytes must remain byte-identical
  across UI changes (empty `git diff src/hardware/`).
