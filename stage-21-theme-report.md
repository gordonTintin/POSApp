# Stage 21 (1x-theme) report — Light SaaS UI direction, Dashboard analytics, Checkout post-sale, polish/clipping

Base tree: `443fc9c`. All edits confined to `src/ui/`, `assets/fonts/`, and
`stage-20-handoff.md` (+ this report). No schema, migrations, `src/core`,
`src/db`, `src/hardware`, `CMakeLists.txt`, `tests/`, `reports/`, or
`design-system/` changes. No `*_cents` maths was added in `src/ui/` (all new
arithmetic is percentage / label formatting on already-formatted values).

## Commits

| Sub-stage | Commit | Summary |
|---|---|---|
| 1x-theme-1 | `850cc09` | Light tokens, layout primitives, clear color |
| 1x-theme-2 | `50896f4` | Slim icon rail + top header bar (menu bar retired) |
| 1x-theme-3 | `332fecc` | Font loading with safe lifetime + vendored Inter / DM Sans |
| 1x-theme-4 | `e72d7c8` | Dashboard analytics redesign |
| 1x-theme-5 | `514299a` | Checkout post-sale panel + completed-sales listing |
| 1x-theme-6 | `78691e9` | Polish/clipping fixes + remaining-page consistency |

## Build / test status (both configs, every sub-stage)

- Debug + Release: 0 warnings, 0 errors.
- CTest: 28/33 pass on this machine at every sub-stage; the 5 failing tests are
  the **pre-existing** date-boundary tests (`pos_smoke`, `stage4_finance_admin`,
  `stage10_reports`, `stage12_reversal`, `stage13_credit`) that fail identically
  on the untouched base `443fc9c` because the local clock (EAT, UTC+3, 00:29) is
  on a different calendar date than UTC. Not caused by any Stage 21 change.
- UI-relevant tests green in both configs at every sub-stage:
  `stage25_confirmations`, `stage26_hotkeys`, `stage32_acceptance_run`,
  `stage35_pdf_receipt`.
- `stage35_pdf_receipt`: passes; `tests/pdf_out/receipt.pdf` SHA-256
  `33E751C2A325FC2FD25322C4414F2C8A0261A13D388D95068A85DFA15B1B3C9F`.
  ESC/POS formatter code untouched (`src/hardware` not modified).
- Headless smoke of all 20 pages at 1280x800 (throwaway probe under the
  gitignored `out/build/probe/`): every page renders draw geometry, no ImGui
  assertion.
- Font self-check output: `POS: fonts = custom (body+heading)` (Inter 18pt
  loaded from `assets/fonts/`).

## Token table (src/ui/ui_common.h, namespace pos::ui::ui::tok)

Light palette (deliberate override of the dark MASTER.md palette):

| Token | Hex / value | Role |
|---|---|---|
| `bg` | `#F7F8FA` | canvas |
| `card` / `child_bg` | `#FFFFFF` | surface |
| `title_bg` | `#FBFCFD` | rail/header surface |
| `muted` | `#F2F3F6` | input / field fill |
| `border` | `#E3E2E9` | divider / border |
| `divisor` | `#EDEDF1` | subtle row divider |
| `primary` / `accent` | `#1A55FF` | blue accent |
| `accent_hi` | `#1041DE` | hover |
| `accent_lo` | `#1239B4` | active |
| `on_accent` | `#FFFFFF` | text on accent |
| `secondary` / `accent_bg` | `#EDF2FF` | tinted active |
| `text` | `#0F172A` | primary text |
| `text_dim` | `#65708D` | secondary |
| `text_faint` | `#B2B8C9` | faint / placeholder |
| `success` | `#16A34A` | ok |
| `warning` | `#D97706` | warn |
| `error` | `#DC2626` | danger |
| `info` | `#1A55FF` | accent-as-info |
| `neutral` | `#65708D` | neutral |
| `ok_bg` / `warn_bg` / `danger_bg` / `neutral_bg` | `#DBF5E2` / `#FDEFD6` / `#FEE2E2` / `#EDEFF6` | badge fills |
| `frame_hover` / `frame_active` | `#EDEFF5` / `#E3E7F1` | frame steps |

Sizing tokens:

| Token | Value |
|---|---|
| `rail_width` | 72 px |
| `header_height` | 56 px |
| `card_padding` | 16 px |
| `card_radius` | 12 px |
| `table_row_height` | 32 px |
| `gutter` | 16 px |
| `compact_bar_height` | 8 px |
| `delta_badge_h` | 20 px |
| `scroll_rows_sm` / `_md` / `_lg` / `_xl` | 240 / 300 / 340 / 420 px |
| `pane_picker_h` / `pane_receipt_h` / `pane_receipt_lg` | 108 / 220 / 240 px |
| `login_card_h` | 430 px |

Layout primitives added: `BeginCard/EndCard`, `SectionHeader`, `KpiMetric`,
`DeltaBadge`, `ProgressBarCompact`, `StatusDot` / `StatusDotLabel`,
`sale_status_color`, `MetricRow`, `HeaderSlotBegin/End`, `numeric_text`,
`trim_copy`, `ScopedFont`, `verify_fonts`, `shutdown_theme`, `body_font`,
`mono_font`.

`main.cpp` `glClearColor` now reads `tok::bg` instead of the hardcoded
`#020617`.

## Shell (theme-2)

- `draw_shell()` no longer sets `ImGuiWindowFlags_MenuBar`; the old ImGui menu
  bar is retired.
- New `draw_header_bar()`: white 56px bar with page title (`page_title()`),
  right-aligned session control (username, role badge, `Sign out` -> existing
  `sign_out()`), and a search box on Checkout / Inventory / Sales only.
  - Checkout: Enter mirrors to `search_buf_` and calls the existing
    `submit_code()` action.
  - Inventory: mirrors to `search_buf_` (display filter, no new query).
  - Sales: mirrors to `search_buf_` (display filter on the sale rows).
  - Plain `InputTextWithHint`, **no** `SetKeyboardFocusHere`; the scanner's
    `!io.WantTextInput` guard pauses only when the user explicitly focuses it.
  - Hidden while `pin_change_required()`.
- `draw_nav_rail()`: slim icon rail with in-tree draw-list glyphs (no icon
  font), tooltip carrying the page name on hover, accent background + 3px
  left indicator bar on the active entry, group dividers, manager-only entries
  rendered with `BeginDisabled(!manager)` exactly as before, PIN-change lock
  still disables the rail.

## Fonts (theme-3)

- `Fonts` struct (`body`, `heading`, `mono`, `loaded`, `verified`) owns all
  cached `ImFont*`. They are assigned only after every
  `AddFontFromFileTTF` call and `io.Fonts->Build()`.
- Candidate list under `assets/fonts/` in priority order:
  `Inter_18pt-Regular/Medium/SemiBold.ttf`, `Inter-Regular/Medium/SemiBold.ttf`,
  `Manrope-Regular/Medium/SemiBold.ttf`, `DMSans-Regular/Medium/Bold.ttf`,
  `DM-Sans-Regular/Medium/Bold.ttf`. Falls back to `AddFontDefault()` and logs
  `POS: warning: no font files matched in assets/fonts/; falling back...`.
  `custom_fonts_loaded()` is derived from actual `AddFontFromFileTTF` success
  (fixes the old directory-presence bug).
- `verify_fonts()` checks every cached pointer is non-null and is a member of
  the current `ImGuiContext`'s `io.Fonts->Fonts`; on failure it logs and resets
  to the atlas's default face.
- `shutdown_theme()` clears the `Fonts` struct; called in `src/ui/main.cpp`
  before **every** `ImGui::DestroyContext()` (window/GL init failure paths and
  the normal shutdown path).
- Vendored static faces from the user-provided `FontDump/` into
  `assets/fonts/`: Inter 18pt Regular/Medium/SemiBold/Bold and DM Sans
  Regular/Medium/Bold (both SIL Open Font License 1.1). `FontDump/` itself is
  left untracked.

## Dashboard (theme-4)

Read-only queries added in `App::refresh_dashboard()` (existing repository
methods only; no writes, no new methods):

- `reports_.daily_summary(yesterday)` — hero delta badge for today.
- `reports_.daily_summary(day)` for the 14 business days ending on
  `dash_date_` (oldest -> newest), each through the Stage 20 business-day
  boundary.
- `reports_.daily_summary(day before window start)` — baseline for the first
  bar.
- `reports_.day_receipts_range(from, dash_date_)` — window net receipts.
- `reports_.tender_breakdown_range(from, dash_date_)` — tender mix.
- `sales_.list_sales(dash_date_, 8)` — recent sales including VOIDED.

Page composition: hero KPI row with delta pills (gross, transactions, net
receipts, avg basket), "Sales analysis" 14-day vertical bar chart (draw-list,
grid lines, hover tooltip with date/gross/transactions/prior-day delta),
tender mix compact bars, "Best days (last 14 days)" ranked rows with bars,
recent sales table with status dots, then today's tender breakdown, low stock
and top sellers with right-aligned numeric columns. Empty day shows zero metrics
plus a "No sales yet" state and "no sales yet" rows.

## Checkout post-sale + completed sales (theme-5)

- `complete_sale()` captures `App::post_sale_` from the committed `SaleOutput`
  and cart BEFORE the cart clears (receipt_no, created_at, cashier, tender,
  subtotal, discount, tax, grand total, tendered, change, itemized lines).
- Cart clears on completion; the post-sale panel persists until `New sale`.
  Actions: `New sale` (clears panel), `Print receipt`, `Reprint` (both call the
  existing `print_last_receipt()`), `View receipt` (toggles the receipt text).
- Completed-sales listing: implemented on the existing `Sales / Void` page
  (no new `PageId`) — searchable via the header search, table with receipt, time,
  tender, total, status dot + label (COMPLETED/VOIDED; REFUNDED maps to neutral
  if ever present), `View` selects a row and shows its itemized lines, plus the
  existing single `Print receipt` (reprint) action.
- Headless proof (throwaway probe under `out/build/probe/`, not committed):
  post-sale visible with receipt_no, grand_total, change = tendered - grand,
  2 lines, cart clear; `list_sales(today)` returns the sale as COMPLETED;
  `sale_lines` returns 2 lines; `receipt_for_sale` returns the cashier; DB
  counts confirm one sale / one audit / one payment written by completion and
  **zero** further writes from the UI paths or from `New sale`.

## Polish / clipping (theme-6)

Inventory table column widths at 1280x800:

| Column | Before | After |
|---|---|---|
| SKU | 110 fixed | 96 fixed |
| Name | stretch 2.0 | stretch 1.8 |
| Category | 120 fixed | 106 fixed |
| Spec | stretch 1.6 | stretch 1.3 |
| Unit | 60 fixed | 52 fixed |
| Price | 100 fixed | 88 fixed |
| Stock | 120 fixed | 136 fixed |
| Actions | 78 fixed | 186 fixed |

Inventory row changes:
- Stock column reads `On hand: 1 · Reorder: 1` with a tooltip
  ("On hand = units currently in stock; Reorder = alert threshold ...").
- Category placeholder `Uncategorized` with tooltip (was `—`); spec placeholder
  `No specs` with tooltip (was `—`); selected-product line says `No supplier`
  (was `no supplier`). No auto-create of categories/suppliers.
- Stock adjustment Reference hint reads `Reference (e.g. PO-123 or GRN-9)`.

Footer timestamp: `as_of()` now renders `Data as of HH:MM:SSZ  (UTC)` so the
clock label is explicitly UTC; the business-day date boundary is untouched
(Stage 20 timezone fix not modified).

Hardcoded heights replaced by tokens:
- Activity Log `420` -> `scroll_rows_xl`; Bulk Import `360` -> `scroll_rows_lg`;
  Checkout cart `300` -> `scroll_rows_md`, search picker `108` ->
  `pane_picker_h`, receipt preview `200` -> `pane_receipt_h`; Customers `240` ->
  `scroll_rows_sm`; Due Reminders `340` -> `scroll_rows_lg`; Expenses `300` ->
  `scroll_rows_md`; Inventory `340` -> `scroll_rows_lg`; Sales `280` ->
  `scroll_rows_md`, receipt preview `220` -> `pane_receipt_h`; Supplier Bills
  `240` -> `scroll_rows_sm`; Transfers `300` -> `scroll_rows_md`; Users `300`
  -> `scroll_rows_md`; login centering `430.0f` -> `login_card_h`.
- Reversal wording already used "Reverse" across Customers, Expenses, Payments
  and Supplier Bills; confirm action labels were left unchanged.

## Known gaps / notes

- No category rollup exists in `ReportsRepository` (no new repository methods
  were added per the freeze); the category breakdown is shown via the existing
  tender mix and top-item outputs instead.
- No REFUNDED sale status exists in the schema checks; `sale_status_color()`
  maps it to neutral for forward-compatibility.
- Older tests that assume UTC date == business date fail on this machine at
  this local time regardless of Stage 21 (same failures on `443fc9c`).
- No graphical screenshot capture was possible in this headless environment;
  the render probe renders every page at 1280x800 and produces draw geometry
  with no ImGui assertions.
