# UI implementation gates

Every UI sub-stage passes these gates before the next one starts.

## Per-sub-stage gates

1. **Build:** Debug and Release both compile with 0 warnings, 0 errors.
2. **Tests:** full `ctest` green in both configs (33/33). At any local time of
   day — re-run with a non-local `TZ` if a test touches dates.
3. **Receipt byte-identity:** `stage35_pdf_receipt` passes and the PDF/ESC/POS
   renderer code is untouched (`src/hardware/`; `git diff` confirms). The PDF
   receipt is **not hash-stable by construction**: `tests/pdf_out/receipt.pdf`
   embeds the receipt number, which includes the current UTC second
   (`RCP-<date>-<HHMMSS>-<seq>`). Byte-identity of the receipt renderer is
   evidenced by (a) an empty `git diff src/hardware/` and (b)
   `stage35_pdf_receipt` green — never by a PDF file hash. The ESC/POS byte
   tests are the ones that are byte-identical and must remain so. Do not "fix"
   the PDF hash by freezing the clock; the timestamp in the receipt is correct
   behavior. (Standing rule + rationale: `invariants-and-tests.md`.)
4. **UI render smoke:** the gitignored headless probe at `out/build/probe/`
   renders every page at 1280x800 (and 1024x720 where supported) with no ImGui
   assertions.
5. **Freeze re-record:** update Debug/Release `pos_app.exe` SHA-256 in
   `stage-20-handoff.md` after the gate run. Only re-hash a binary whose source
   actually changed; a test-only commit leaves `pos_app.exe` unchanged.

## Scope gates

- Edits confined to `src/ui/` and `assets/fonts/` (plus `stage-20-handoff.md`
  and the stage reports). No `schema.sql`, migrations, `src/core`, `src/db`,
  `src/hardware`, `CMakeLists.txt`, `tests/`, `reports/`, or `design-system/`
  changes during a UI sub-stage.
- No `*_cents` integer maths added in `src/ui/` — display formatting only.
- Authz, transaction/audit/outbox boundaries, per-dialog confirm seam, and
  hotkey/scanner behavior preserved: Enter = scanner terminator only, F1/F2
  gated, no hotkey while a modal is open, header search never steals focus.
- Manager-only rail entries preserved (`BeginDisabled(!manager)`), PIN-change
  lock unchanged.
- Deferred items stay absent: C6 multi-location UI, A2 hold/park, Option B
  seam split, B2/B3/C7/C8; Dashboard category rollup deferred to the repository
  pass.

## Test-date gate (Stage 21 close-out)

Any test that queries a repository's single-day functions
(`daily_summary`, `tender_breakdown`, `top_items`, `day_receipts`,
`profit_summary`, `credit_sales_summary`, `payments.list`, `expenses.list`,
`per_cashier_range`) must pass the **business day** from
`pos::core::today_business_date(ShopSettings(...).business_timezone())`, never
the UTC `pos::core::iso_today()`. `iso_today()` is only correct for raw SQL
whose predicate is explicitly UTC (`created_at >= date AND created_at < date+1`).
