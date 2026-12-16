# Stage 23 — ship-blocker UI fixes (report)

Base `77e1c96` / code `254ce9d`. Edits confined to `src/ui/` + docs. No schema,
no repository, no migration, no `tests/` change, no `src/hardware/` change, no
new dependency.

## Commits

| Sub-stage | Commit | Build | CTest |
|---|---|---|---|
| 23-1 New customer modal + card ID fix | `c73dd92` | Debug+Release 0 warnings | 33/33 both |
| 23-2 palette + Medium body + Vista buttons | `eb3d9bc` | Debug+Release 0 warnings | 33/33 both |
| 23-3 smart tables | `86afa58` | Debug+Release 0 warnings | 33/33 both |
| 23-4 small modals | `8e21305` | Debug+Release 0 warnings | 33/33 both |
| 23-5 checkout quick-pick | `6c18002` | Debug+Release 0 warnings | 33/33 both |

## 23-1 — dead button + conflicting IDs

**23-1a New customer.** Not a dead click: the button called
`app.clear_customer_form()` and the create form was an **inline section below
the customer list**, below the fold. Fix: shared small modal
(`BeginSmallModal` in `ui_common.h`, pulled forward from 23-4) —
`customer_form_visible_` flag in `App.h`; "New customer" and "Edit" open the
modal; Create/Save closes it on success; Cancel resets. No new action added
(existing `clear_customer_form` / `open_edit_customer` / `save_customer`).

**23-1b Reports "2 visible items with conflicting ID".** Root cause: the card
helpers used fixed ImGui child IDs and the Reports page drew four
`metric_card()`s in one table row — `BeginChild("##metriccard")` × 4 in the
same scope. The Dashboard hero row had the same pattern via
`BeginCard("##hero")` × 4. Fix inside the helper (not call sites):
`next_card_id()` monotonic counter appended to the child ID in both
`metric_card()` (`##metriccard<n>`) and `BeginCard("<id>#<n>")`, so every
caller/page gets a unique child ID for free.

Console evidence at the tip (headless per-page loop, stderr capture
`out/build/console_probe_stderr.txt`): **21 lines total** — 20×
`--- page <name> ok` + `CONSOLE PROBE DONE`; **0** lines matching
`conflicting|Programmer|Assert|imgui-error`. Component probe
(`conflict_probe.cpp`): frame with 4 `metric_card`s + 4 `BeginCard("##hero")`
renders clean; ImGui's `ConfigDebugHighlightIdConflicts` is active (1).

## 23-2 — palette, weight, Vista buttons

Palette token values changed in `src/ui/ui_common.h` (call sites untouched):

| Token | Hex |
|---|---|
| bg / card | `#F7F8FA` / `#FFFFFF` |
| border / divisor | `#E3E2E9` / `#EDEDF1` |
| accent / accent_hi / accent_lo | `#1A55FF` / `#1748DB` / `#123DB8` |
| on_accent | `#FFFFFF` |
| text / text_dim / text_faint | `#0F172A` / `#475569` / `#94A3B8` |
| success / warning / error / neutral | `#16A34A` / `#D97706` / `#DC2626` / `#64748B` |
| btn_fill / btn_border / btn_hover / btn_active | `#FFFFFF` / `#C7CBD4` / `#EEF2FF` / `#E0E8FF` |

Font: body face switched Regular → **Medium** (`Inter_18pt-Medium.ttf`, with
Regular fallback if absent); heading stays SemiBold (`Inter_18pt-SemiBold.ttf`).
Chosen Medium because Regular 15px read thin on the light canvas; render probe
100% of 20 pages at 1024×720/1280×800/1600×900 shows no new clipping.

Vista buttons globally in `apply_theme()`: `ImGuiCol_Button=#FFFFFF`,
`ButtonHovered=#EEF2FF`, `ButtonActive=#E0E8FF`, `Border=#C7CBD4`,
`FrameRounding=6`, `FrameBorderSize=1`. `PrimaryButton()` helper (blue fill,
white text) wired to Sign in, Complete sale, Create/Save customer, and the form
Record/Create buttons. `ConfirmDialog` untouched (still its own
`BeginPopupModal("##confirm")`); `stage25_confirmations`/`stage26_hotkeys`
green. `BeginDisabled` dim still applies (Style.Alpha × 0.60).

Grep `ImVec4(` in `src/ui/`: only `numeric_text` default arg (`ImVec4(0,0,0,0)`)
remains — no hardcoded colours in any page.

## 23-3 — smart tables

Added `kSmartTableFlags` (kTableFlags + ScrollY) and
`smart_table_height(rows)` = `rows * table_row_height + chrome` clamped to
`GetContentRegionAvail().y` — sized to rows when small, scrolls internally
when long (sticky header via ScrollY).

Adopted (replaced fixed `tok::scroll_rows_*` height):
inventory, sales, payments, expenses, due reminders, users, activity log,
customers, purchase orders, supplier bills, transfers, bulk import.
Skipped: Reports (its tables are short non-scroll tables; KPI row/cash/tenders/
cashiers fit without scroll), Dashboard, Delivery, Settings, Account/About —
unchanged non-scrolling tables. No page-level scrollbar at 1600×900.

## 23-4 — small modals

`BeginSmallModal(const char* id, float width)` in `ui_common.h`: opens the
popup if needed, width = `min(fixed, 0.45 * DisplaySize.x)`, centered
`SetNextWindowPos(center, Appearing)`, `SetNextWindowSize(ImVec2(w,0), Appearing)`
with `AlwaysAutoResize` height, rounded 12px, card padding. Used by:
- Due reminder modal (reported offender): `480` (was 520) → clamps to 480–576
  depending on viewport (45% of 1280 = 576).
- Record payment `480`, Record expense `520`, Product form `640`→ min(640,
  45% of display), Category `460`, Supplier `480`, Customer `480`.
`ConfirmDialog` seam untouched.

## 23-5 — checkout quick-pick

Tile strip `##quick_pick` above the cart (3-column table). Source: the
dashboard's already-fetched `dash_top_items_` (14-day top sellers, read-only;
price looked up via existing `products_.find_by_sku` — no new repository
method). Empty history: falls back to active `stock_rows_` sorted by
`quantity_on_hand` (top 6) with caption
"Popular items appear here after sales." Clicking a tile writes the SKU to
`barcode_buf_` and calls the existing `submit_code()` path → `add_to_cart`;
each tile has `PushID(sku)`. `go_to(Checkout)` marks `dash_dirty_` and
`stock_dirty_` so the strip is populated on entry.

## 23-6 — console

No remaining ImGui errors at the tip (22/23 console capture clean: see 23-1).
No wrong/blank report numbers observed in the probe. Nothing to patch.

## Gates

- `git diff 254ce9d..HEAD -- src/hardware tests` empty → ESC/POS bytes
  unchanged; `stage35_pdf_receipt` green (PDF not hash-stable by construction —
  `invariants-and-tests.md`).
- Debug+Release 0 warnings, CTest 33/33 at each commit (three-timezone proof
  stands from `ff15e19`; Stage 23 touched no dates/tests).
- `stage32_acceptance_run`: 41 checks, 0 failures.

## Freeze re-record (tip `6c18002`)

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 8e9b90766d50d9aacf95a8d6b1cf41e2bcaf01ced6edd9a790e5a6af9596ca3a |
| Release `pos_app.exe` | 24c1b1a4821f0fba9ae26be9253c57aeb09b4060bba2abc8e914a73435915a28 |

`stage-20-handoff.md` TIP STATE and `hardware-session-runsheet.md` name
`6c18002` / Release `24c1b1a4…5a28`; earlier hashes marked superseded.
