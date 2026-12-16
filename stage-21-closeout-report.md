# Stage 21 close-out report

## Part 1 — the five date-boundary failures

Reproduced at 00:29 and 01:24–01:58 EAT on this machine: `iso_now()` =
`2026-12-14T22:xxZ`, UTC date = `2026-12-14`, business timezone = machine local
(`business_timezone` setting = `''`), `today_business_date('')` =
`2026-12-15`; business-day window = `2026-12-14T21:00:00Z .. 2026-12-15T21:00:00Z`.

Row evidence (probe `out/build/triage/probe_rows.cpp`, gitignored):

```
iso_now=2026-12-14T22:27:13Z  iso_today(UTC)=2026-12-14  business_timezone=''  biz_today=2026-12-15
  sale created_at = 2026-12-14T22:27:13Z  grand=345
  daily_summary(utc_today)  txn=0 gross=0
  daily_summary(biz_today)  txn=1 gross=345
  tender_breakdown(utc_today)=0  tender_breakdown(biz_today)=1
  top_items(utc_today)=0  top_items(biz_today)=1
  day_receipts(utc_today).net=0  day_receipts(biz_today).net=345
  expense(blank date) expense_date = 2026-12-15  list(utc_today)=0 list(biz_today)=1
  payment(blank paid_at) paid_at = 2026-12-14T22:27:13Z  list(utc_today)=0 list(biz_today)=2
```

The product is right: a sale rung at 22:27Z on Dec 14 is a Dec 15 local
business day (Nairobi is UTC+3, so 01:27 local). Stage 20 changed the single-day
queries to resolve the business-day window; the tests still passed UTC
`iso_today()`, which between 00:00 and 03:00 EAT is the previous calendar date.
The rows exist and the business-day query finds them — **Bucket A for all
five**. No Bucket B finding: no boundary code or call site returns a wrong day.

| # | Test binary | Failing assertion | Expected | Actual (01:xx EAT) | Bucket |
|---|---|---|---|---|---|
| 1 | `pos_smoke` | `check(summary.gross_sales_cents == 345, "daily summary gross == 345")` (+ count/tax/avg basket, tender breakdown, top sellers, the `day_receipts` group — 14 checks) | txn 1, gross 345 (business day Dec 15) | 0 (queried UTC Dec 14) | A |
| 2 | `stage4_finance_admin` | `check(f.payments.list(pos::core::iso_today(), 10).size() == 1, "payment is listed for today")` | 1 row in business day | 0 (paid_at 22:xxZ Dec 14, queried UTC Dec 14 day window = Dec 13T21:00Z..Dec 14T21:00Z) | A |
| 3 | `stage4_finance_admin` | `check(f.expenses.list(pos::core::iso_today(), pos::core::iso_today()).size() == 1, "expense_date defaults to today")` | 1 row (expense_date defaulted to business day 2026-12-15) | 0 (queried 2026-12-14) | A |
| 4 | `stage10_reports` | `check(pr.revenue_net_cents == 2000, "revenue is net of tax (2000)")` (+ tax 300, COGS 800, gross profit 1200) | 2000/300/800/1200 for business day | 0 (profit_summary(UTC Dec 14)) | A |
| 5 | `stage12_reversal` | `check(before.gross_cents == 1000 && ... net 1000, "before reversal: Gross 1000, Reversals 0, Net 1000")` (+ net = gross - reversals, positive figure, mixed day) | 1000/0/1000 | 0 (day_receipts(UTC Dec 14)) | A |
| 6 | `stage13_credit` | `check(r.sale_driven_cents == 1000 && ... net 1000, "day_receipts keeps its five fields and values (no credit sales yet)")` (+ cash unchanged, credit_sales_summary 1 sale/1000) | 1000/0/1000/0/1000 | 0 (day_receipts(UTC Dec 14)) | A |

(The prompt's "5 failing tests" are binaries 2–5 plus `pos_smoke`; the
assertion rows above are every failing check inside those binaries.)

### Fix (test-only commit `test: pin date-boundary assertions to business day`)

In each of `tests/pos_smoke.cpp`, `tests/stage4_finance_admin_test.cpp`,
`tests/stage10_reports_test.cpp`, `tests/stage12_reversal_test.cpp`,
`tests/stage13_credit_test.cpp`, `tests/stage20_supplier_bill_test.cpp`
(the last was passing at 01:xx only by luck — it still queried `iso_today()`):
replace the per-day query argument with

```cpp
const std::string biz_today = pos::core::today_business_date(
    pos::settings::ShopSettings(<settings repo>).business_timezone());
```

The raw analytics SQL check in `pos_smoke` keeps `today_iso()` because its
predicate is explicitly UTC-midnight (`created_at >= date AND created_at <
date+1`) and does not use the business window.

### Dual-timezone proof (both configs, 33/33)

| Run | Process TZ | Debug | Release |
|---|---|---|---|
| 01:2x EAT (local default) | `E. Africa Standard Time` (UTC+3) | 33/33 | 33/33 |
| Western zone | `Pacific/Honolulu` (UTC-10) | 33/33 | 33/33 |
| Eastern zone | `Asia/Tokyo` (UTC+9) | 33/33 | — |

`stage35_pdf_receipt` passes in every run; `src/hardware/` has no diff across
the whole Stage 21 arc (renderer bytes unchanged). `tests/pdf_out/receipt.pdf`
is not hash-stable across runs by construction — the fixture's
`record_sale()` receipt number embeds the current UTC second and the PDF
prints it (first diff byte 518: `ReceiptRCP-20261214225004-000001`), so
byte-identity is proven by the empty `src/hardware/` diff + green test, not by
artifact SHA-256.

## Part 2 — theme gaps recorded in `ui-plan.md`

- Category breakdown on Dashboard needs a read-only `ReportsRepository` rollup
  by category over a window — a repository change, deferred to the first
  post-theme repository pass; the Dashboard currently shows tender mix and top
  items instead. (In `ui-plan.md`, no repository method added.)
- Status dot mapping table in `ui-plan.md`: `COMPLETED` -> `tok::success`,
  `VOIDED` -> `tok::error`, `REFUNDED`/unknown -> `tok::neutral` (not produced
  by the schema: `sales.status CHECK IN ('COMPLETED','VOIDED')`). No status can
  appear on a sale row without a mapping. Other status lists (PO, supplier
  bills, due reminders) are text badges, not dots. Stage 17c added
  `supplier_bills.status` (`OPEN`/`PAID`/`CANCELLED`) only to its own table.

## Part 3 — missing docs and FontDump

- `ui-design-review.md` and `ui-implementation-gates.md` did not exist; both
  are now created at the repo root (the review records the real divergence
  list: tokenized heights, Payments + Purchase Orders swept in close-out,
  action-bar/shell positions, wording consistency, Inventory column widths).
  `ui-plan.md` and `stage-20-handoff.md` now exist too.
- `FontDump/` is now in `.gitignore` (`/FontDump/`); it stays on disk as the
  working dump and cannot be swept into a commit. Vendored static faces are in
  `assets/fonts/` (Inter 18pt Regular/Medium/SemiBold/Bold, DM Sans
  Regular/Medium/Bold, both SIL OFL 1.1).

## Part 4 — freeze re-record

Test-only commit changed only `tests/`; the close-out sweep also replaced the
two remaining hardcoded ScrollY literals (`payments_page.cpp` 360 -> token,
`purchase_orders_page.cpp` 240 -> token), so `pos_app.exe` changed once more.
Recorded in `stage-20-handoff.md`:

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 401a3ae586730239a6f62b58fa6bf220a4e3fb278f1810a5572b22e8fa928041 |
| Release `pos_app.exe` | eea0915d81deb2d1c0338a61155b8f870abf1b8485dfacf77048d7b8c8d7433b |
