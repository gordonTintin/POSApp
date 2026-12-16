# Stage 24 — modal positioning + page-fit fixes (report)

Base `4d9d5ff` (docs over `6c18002`). Edits confined to `src/ui/` + docs +
gitignored probes. No schema, no repository, no migration, no `tests/` change,
no `src/hardware/` change, no new dependency.

## Commits

| Sub-stage | Commit | Build | CTest |
|---|---|---|---|
| 24-1 modals centred | `b6b1582` | Debug+Release 0 warnings | 33/33 both |
| 24-2..24-4 page-fit | `2c5b36d` | Debug+Release 0 warnings | 33/33 both |
| docs + re-freeze | (this commit) | — | — |

`git diff 254ce9d..HEAD -- src/hardware tests` empty. `stage35_pdf_receipt`
green. Console capture at tip: 21 lines (20 `--- page <name> ok` markers +
`CONSOLE PROBE DONE`), zero `conflicting ID` / `Programmer error` lines.

## 24-1 — modals centred and small

Diagnosis: the wrapper itself was already using
`GetMainViewport()->GetCenter()` + `(0.5, 0.5)` pivot, but the position/size
were `ImGuiCond_Appearing` only, so a modal opened, closed and reopened
without being destroyed kept its old position/size (and the `##product_form`
640 px width exceeded 45% of a 1024 display because the size was only set on
appearing). Nothing else draws a modal window with its own position; the
ConfirmDialog is untouched.

Fix in `ui_common.h` `BeginSmallModal(id, width)`:
- `SetNextWindowPos(vp->Pos + DisplaySize*0.5f, ImGuiCond_Always, ImVec2(0.5f, 0.5f))`
  — re-centres every frame while open, pivot on the centre.
- `SetNextWindowSize(ImVec2(min(width, 0.45*DisplaySize.x), 0), ImGuiCond_Always)`
  + `AlwaysAutoResize` height; both calls immediately before `BeginPopupModal`.
- An attempt to add `SetNextWindowSizeConstraints` caused the render probe to
  crash (assert window-sizing path) and was removed; height stays
  content-driven (auto), width clamped.
- `##product_form` 640 → clamped to 576 at 1280 and 460 at 1024; customer,
  category, supplier, payment, expense, reminder all 460–480.

Probe (`out/build/probe/layout_probe.cpp`) — every modal inside viewport
`pos.x >= 0 && pos.y >= 0 && pos.x+size.x <= DisplaySize.x && pos.y+size.y <= DisplaySize.y`:

| Size | customer | product | category | supplier | payment | expense | reminder |
|---|---|---|---|---|---|---|---|
| 1280×800 | (400,258) 480×283 ✓ | (352,132) 576×535 ✓ | (410,285) 460×230 ✓ | (400,246) 480×308 ✓ | (400,258) 480×283 ✓ | ✓ | ✓ |
| 1024×720 | (282,218) 460×283 ✓ | (282,92) 460×535 ✓ | (282,245) 460×230 ✓ | (282,206) 460×308 ✓ | ✓ | ✓ | ✓ |
| 1600×900 | (560,308) 480×283 ✓ | (480,182) 640×535 ✓ | (570,335) 460×230 ✓ | (560,296) 480×308 ✓ | ✓ | ✓ | ✓ |

## 24-2 — Checkout fit + cart sizing

Root cause found by measurement: `##totals` was a `BeginChild("##totals", ImVec2(0,0))`
inside the right cell of `##checkout_split` — `BeginChild(0,0)` fills the
remaining window height, so the right column stretched to the bottom of the
page and `##checkout_split`'s row grew with it (content 920 vs 740 viewport).

Fix:
- `##totals` is now `AutoResizeY` (`ImGuiChildFlags_Borders | AutoResizeY | AlwaysUseWindowPadding`)
  so the totals/tender/Complete sale block sits at the top of the right column
  and is always visible.
- Cart table uses `kSmartTableFlags` with height = `min(rows*row_h + 52, avail - 8)`
  — sized to rows, scrolls internally when long (sticky header).
- Probe: Checkout ScrollMax.y 180 → **0** at 1280/1024/1600; Complete sale
  bottom y=550 at 1280×800 (inside the 800 viewport).

## 24-3 — Inventory adjustment reachable

`##stock` smart table passes `reserve = 190` so the Stock adjustment panel
(selected line + one row of Delta/Reason/Reference + Apply adjustment) fits
below the table without page scroll; "New product" is in the toolbar (top of
page). Probe: Inventory ScrollMax.y 39 → **0** at all three sizes.

## 24-4 — Reports fit + page-scroll sweep

- Reports: KPI strip on top, then a two-column table: left = Cash view + Tender
  breakdown; right = Export (pinned at top of the right column) + By cashier.
  ScrollMax.y 611 → **0**.
- Shared root cause for the remaining pages: `state_banner()` used
  `BeginChild("##statebanner", ImVec2(0,0))` (fills the remaining page height);
  fixed to auto-height, and `metric_card()`/`BeginCard()` zero-size children now
  auto-height (`ImGuiChildFlags_AutoResizeY`) so KPI rows and card rows stop
  stretching to the bottom of the page.
- Shared rule: `##page_content` is `ImGuiWindowFlags_NoScrollbar | NoScrollWithMouse`
  — the page itself never scrolls; tables scroll inside `smart_table_height`.
- Reserves added for panels below tables: inventory 190, sales 230, expenses
  300, purchase orders 360, supplier bills 400, transfers 80, users 230, bulk
  import 80, activity log 80, due reminders 200, customers 240, settings 190.
- Settings table converted to `kSmartTableFlags` + `smart_table_height(..., 190)`.

### Page scroll matrix — before / after (ScrollMax.y of `##page_content`, max over 3 frames)

| Page | Before 1280×800 | Before 1024×720 | Before 1600×900 | After (all three) |
|---|---|---|---|---|
| Checkout | 180 | 180 | 180 | 0 |
| Inventory | 39 | 39 | 39 | 0 |
| SalesVoid | 89 | 89 | 89 | 0 |
| Categories | 0 | 0 | 0 | 0 |
| Suppliers | 39 | 39 | 39 | 0 |
| Payments | 1019 | 939 | 1119 | 0 |
| Expenses | 848 | 768 | 948 | 0 |
| DueReminders | 89 | 89 | 89 | 0 |
| Customers | 89 | 89 | 89 | 0 |
| Transfers | 39 | 39 | 39 | 0 |
| PurchaseOrders | 170 | 170 | 170 | 0 |
| SupplierBills | 170 | 170 | 170 | 0 |
| Reports | 611 | 611 | 611 | 0 |
| Dashboard | 504 | 504 | 504 | 0 |
| UserManagement | 39 | 39 | 39 | 0 |
| Settings | 157 | 237 | 57 | 0 |
| ActivityLog | 0 | 0 | 0 | 0 |
| BulkImport | 39 | 39 | 39 | 0 |
| MyAccount | 0 | 0 | 0 | 0 |
| About | 39 | 39 | 39 | 0 |

After: **all 20 pages ScrollMax.y = 0 at 1280×800, 1024×720, 1600×900**
(content height < window height on every page; clip negative everywhere).
Export CSV bottom y=231 at 1280×800 (inside); Complete sale bottom y=550.

## Freeze re-record (tip `2c5b36d`)

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 2ae0314440c8228e30e80d72232257adc520595be82c8b9aa89ff9c26a51fb48 |
| Release `pos_app.exe` | e8fc2e792d2313604b1078b7a49e8762f4d35030b2241776f1cdb7af74881bc2 |

`stage-20-handoff.md` TIP STATE and `hardware-session-runsheet.md` name
`2c5b36d` / Release `e8fc2e79...1bc2`; earlier hashes marked superseded.
