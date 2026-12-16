# Stage 25 — DPI / resolution calibration + dashboard overflow fix (report)

Base `74f6b04` (code `2c5b36d`). Edits confined to `src/ui/` + docs + gitignored
probes. No schema, repository, migration, `tests/`, `src/hardware/`, or
`CMakeLists.txt` changes. No new dependency.

## Commit

| Sub-stage | Commit | Build | CTest |
|---|---|---|---|
| 25-1..25-3 | `5ffe1d5` | Debug+Release 0 warnings | 33/33 both |

`git diff 74f6b04 -- src/hardware tests` empty. `stage35_pdf_receipt` green;
`stage32_acceptance_run` 41 checks 0 failures; console probe 21 lines, zero
conflicting-ID / Programmer error lines.

## 25-1 — DPI scale, one factor

`src/ui/main.cpp` (after the GL context, before `CreateContext()`):
- `SDL_GetWindowSize` vs `SDL_GL_GetDrawableSize`: if drawable > logical (SDL
  HiDPI path, e.g. 1920×1080 @ 150% → logical 1280×720 / drawable 1920×1080)
  then the OS/SDL already scaled — our own scale is **1.0** (no double scale).
  Otherwise (DPI-unaware window, drawable == logical) scale =
  `SDL_GetDisplayDPI / 96.0f`, clamped [1.0, 2.0].
- `POS_DPI_SCALE` env override (1.0..2.0) for testing.
- Logs on startup: `POS: dpi_scale = 1.00 (window 1280x800, drawable 1280x800, hidpi=0)`.
  With `POS_DPI_SCALE=1.5`: `POS: dpi_scale = 1.50 (window 1280x800, drawable 1280x800, hidpi=0)`.

`src/ui/App.cpp` `apply_theme()`:
- `ui::set_dpi_scale(scale)` before `apply_theme()`.
- `style.ScaleAllSizes(dpi)` once (WindowPadding, FramePadding, ItemSpacing,
  CellPadding, rounding, ScrollbarSize all follow).
- Fonts loaded at `base * dpi` (body 15→22.5, heading 20→30, small 13→19.5 at
  1.5); no `FontGlobalScale` (left 1.0).
- Header height, rail width/pill height/radius, icon/text offsets scale by the
  same `dpi_scale()`; `card_padding`, `card_radius`, `round_*` in
  `BeginCard`/`card_style_begin`/`state_banner`/`BeginSmallModal`/badges go
  through `ui::px()`.

Measured on this machine (headless run, 1280×800): scale 1.0 →
`windowPadding = 12.0`; scale 1.5 → `windowPadding = 18.0` (12 × 1.5).
DisplaySize = window logical size; DisplayFramebufferScale = drawable/logical
(SDL2 backend); GL viewport = drawable size (main.cpp frame loop unchanged).

## 25-2 — Dashboard bounded grid + page-fit

- Dashboard: hero KPI strip pinned at the top; everything below it (empty
  state, 14-day sales-analysis graph, tender mix, best days, recent sales,
  tender breakdown, low stock, top sellers, footer) moved into
  `BeginChild("##dash_grid", GetContentRegionAvail(), None, 0)` — a bounded child
  that scrolls internally when the viewport is 720p/1080p or scaled. The page
  chrome and `##page_content` stay `NoScrollbar`.
- Checkout: left work area (scan/search + quick-pick + cart) is `##checkout_left`
  scrolling child; right payment column is `##checkout_right` bounded child
  with the totals card + tender + tendered + Complete sale (compact CTA padding
  `space_md`). At 1280×720 @1.0 the right column content is 466px in 644 →
  Complete sale visible without scrolling; at 1.5 the column scrolls itself.
- Pages that overflowed at 1280×720 @1.5 and were wrapped in
  `BeginPageBody`/`EndPageBody` (bounded scrolling child): Categories, Payments,
  Reports, MyAccount. (Checkout handled above.)
- `##page_content` keeps `NoScrollbar | NoScrollWithMouse` — page scroll not
  re-enabled.

### Scroll / reachability matrix — five sizes × two scales

Criterion per page: `##page_content` ScrollMax.y = 0, and either content fits
(contentOver ≤ 0) or a bounded internal scroll child exists (reachable).
Probe: `out/build/probe/layout_probe.cpp`.

| Page | 1280×720 @1.0 | 1280×800 @1.0 | 1024×720 @1.0 | 1600×900 @1.0 | 2560×1440 @1.0 | 1280×720 @1.5 | 1280×800 @1.5 | 1024×720 @1.5 | 1600×900 @1.5 | 2560×1440 @1.5 |
|---|---|---|---|---|---|---|---|---|---|---|
| Checkout | fits | fits | fits | fits | fits | bounded child | bounded child | bounded child | bounded child | fits |
| Inventory | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| SalesVoid | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| Categories | fits | fits | fits | fits | fits | bounded child | bounded child | bounded child | fits | fits |
| Suppliers | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| Payments | fits | fits | fits | fits | fits | bounded child | bounded child | bounded child | bounded child | fits |
| Expenses | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| DueReminders | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| Customers | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| Transfers | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| PurchaseOrders | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| SupplierBills | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| Reports | fits | fits | fits | fits | fits | bounded child | bounded child | bounded child | fits | fits |
| Dashboard | bounded child | bounded child | bounded child | bounded child | fits | bounded child | bounded child | bounded child | bounded child | fits |
| UserManagement | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| Settings | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| ActivityLog | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| BulkImport | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |
| MyAccount | fits | fits | fits | fits | fits | bounded child | bounded child | bounded child | fits | fits |
| About | fits | fits | fits | fits | fits | fits | fits | fits | fits | fits |

All 20 pages: `pageScroll=0` and `reachable=yes` in all 10 cells. At scale 1.0
(real 720p/1080p/1440p at 100%) every page fits; the Dashboard scrolls its own
grid (`##dash_grid`) because its stacked analytics exceed the viewport at
≤1080p and at 1.0 1600×900 it still (bounded child, not clipped). At 1.5
(150% DPI) the pages that scale out of a 720p/800 viewport scroll a bounded
body child instead of clipping.

Modals (opened from Customers, 1280×800, both scales): customer, product,
category, supplier, payment, expense, reminder all `inside=true`
(pos=(400,258) size=(480×283) etc. at 1.0).

`1280×720 export bottom y=231.0 (viewport 720)` at scale 1.0 (inside);
`330.0` at 1.5.

## 25-3 — Reserve clamp audit

`smart_table_height(rows, compact, reserve)` now clamps:
`reserve_eff = min(reserve * dpi, avail.y * 0.6f)`, `limit = avail.y - reserve_eff`,
`max_h = max(limit, 100*dpi)`; height = `min(rows*row_h*dpi + chrome, max_h)`.
So a 400 reserve on a 720-high window becomes ≤60% of available and the table
shrinks, never to zero. Per-page reserves: inventory 190, sales 230, expenses
300, POs 360, bills 400, transfers 80, users 230, import 80, activity 80,
reminders 200, customers 240, settings 190. At 1280×720 @1.0 all tables are
non-zero and every page reachable (matrix above; contentOver negative except
the bounded-child pages which scroll internally).

## Freeze re-record (tip `5ffe1d5`)

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | b62cd1959e7d3af4c0cbac27e57fe65b8f670679fe30ca7d4c16c37d4ec1984b |
| Release `pos_app.exe` | ba41da40eb891d17c55f2cf32e1e3855d5a75ce321b0a0e1b50a66657df5ed0e |

`stage-20-handoff.md` TIP STATE and `hardware-session-runsheet.md` name
`5ffe1d5` / Release `ba41da40...ed0e`; older hashes marked superseded.

Note: a debug `pos_app.exe` (PID 8344, started 21:38 by the user under the VS
debug console) was holding the linker output; the user approved stopping it.

## Stage 25 close-out evidence (appended)

### 1440p measurement (local, Stage 25)

- Display 2560×1440; `GetDpiForWindow = 96`; `GetScaleFactorForMonitor = 100`;
  `SDL_GetDisplayDPI = 96` → **dpi_scale = 1.0**.
- Branch that fired: **display DPI 96 / 100% → scale 1.0** (the
  `SDL_GetDisplayDPI/96` branch with ddpi=96), **not** the 1.5 branch.
- At 1.0: `WindowPadding = (12.0, 12.0)`, `GetFontSize() = 15.0` (probe:
  `DisplaySize=(2560,1377) DisplayFramebufferScale=(1.000,1.000)`).
- Re-read on this machine, `out/build/x64-release/dpi_probe.exe`:

```
displays=1
display 0: bounds 2560x1440  DPI(0)=96.00/96.00/96.00
window=1280x800 drawable=1280x800
after 2560x1440 request: window=2560x1377 drawable=2560x1377
after PMv2: system dpi=96
after PMv2 + 2560x1440 request: window=2560x1377 drawable=2560x1377
GetDpiForWindow=96 (scale 1.00)
GetScaleFactorForMonitor=100 (scale 1.00)
process DPI awareness: 2 (0=unaware,1=sys,2=permonitor)
POS: fonts = custom (body+heading)
FROZEN-EQUIVALENT: dpi_scale=1.00 branch=SDL_GetDisplayDPI/96 DisplaySize=(2560,1377) DisplayFramebufferScale=(1.000,1.000) font=15.0 WindowPadding=(12.0,12.0)
```

- **Verdict:** this 1440p monitor reports 100% DPI, so the app runs at scale
  1.0 — the layout is the 1.0 branch of the 5-size probe matrix (2560×1440
  column), not clipped after Stage 25. Any clipping the user saw predates
  Stage 25: the Stage 24 NoScrollbar page plus zero-size-child stretch was the
  cause, and Stage 25 fixed it.
- Real screenshots via `PrintWindow` on the running app (2560×1377 client,
  rendered from the real GL context, crisp glyphs): `out/build/real_checkout_2560.png`,
  `out/build/real_dashboard_2560.png` (the second shows the Reports page —
  Export CSV and the two-column layout inside the viewport). 1440p verification
  is therefore both by numbers (DPI readings + the 5-size probe at scale 1.0)
  and by these real-window screenshots.
- `out/build/shot_dash_2560x1440.png` (the earlier headless software-rasteriser
  capture) has blocky glyphs: the probe's rasteriser does not sample the font
  atlas. Not a rendering bug — noted, not chased.

### Modal at 1280×720

Rebuilt and re-ran `layout_probe` at tip `4a349fe` (`out/build/lp_1200.txt`),
7 modals × 2 scales, 1280×720:

```
scale 1.00:
modal 1280x720 customer pos=(400,218) size=(480x283) inside=true
modal 1280x720 product  pos=(400,218) size=(480x283) inside=true
modal 1280x720 category pos=(400,218) size=(480x283) inside=true
modal 1280x720 supplier pos=(400,218) size=(480x283) inside=true
modal 1280x720 payment  pos=(400,218) size=(480x283) inside=true
modal 1280x720 expense  pos=(400,218) size=(480x283) inside=true
modal 1280x720 reminder pos=(400,218) size=(480x283) inside=true
scale 1.50:
modal 1280x720 customer pos=(400,149) size=(480x421) inside=true
modal 1280x720 product  pos=(400,149) size=(480x421) inside=true
modal 1280x720 category pos=(400,149) size=(480x421) inside=true
modal 1280x720 supplier pos=(400,149) size=(480x421) inside=true
modal 1280x720 payment  pos=(400,149) size=(480x421) inside=true
modal 1280x720 expense  pos=(400,149) size=(480x421) inside=true
modal 1280x720 reminder pos=(400,149) size=(480x421) inside=true
1280x720 export bottom y=231.0 (viewport 720)   | 1.5: 330.0 (viewport 720)
LAYOUT PROBE OK
```

All seven modals fit at 1280×720 at both scales (product at 1.5: size
480×421, bottom y=570 ≤ 720). **No code change** — the modal-clamp edit was
not needed.

### LNK1168

Recorded under LNK1168 in `build-flakes.md` (open debug `pos_app.exe` held the
linker output; closed before rebuilding).

### Tag / release note

`release-note-v1.0.0-proposed.md` does not exist in the tree or in git history
(never committed; the checklist's "printer-untested" sentence and ten deferred
items are only echoed in `pre-ship-checklist.md` E). Tagging with a
substituted release note was not acceptable, so the decision is recorded in
one line in `release-criteria.md`: **tag deferred for Stage 26 tax changes**
(KES / optional tax / VAT-number receipt fields); no tag was created, no tax
code started.

### Hashes and tip

No code changed (`git diff 5ffe1d5..HEAD -- src` empty). Release stays
`ba41da40eb891d17c55f2cf32e1e3855d5a75ce321b0a0e1b50a66657df5ed0e`
(Debug `b62cd1959e7d3af4c0cbac27e57fe65b8f670679fe30ca7d4c16c37d4ec1984b`);
the docs commit moves the tip, not the binary hash. `git tag -n` is empty.

### 5-size probe full output at tip (1280×720 excerpt)

All 20 pages `pageScroll=0 reachable=yes` per size; `LAYOUT PROBE OK`
(see `out/build/lp_1200.txt`, gitignored).
