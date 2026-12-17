# Stage 20 handoff — frozen binary record

> **TIP STATE (read this first).** Tip: `40da09d` (Stage 26.2), over
> `c674f12` (Stage 26.1), over `0836c32` (docs moves), over the squashed root
> `fa41ea7`. Debug + Release **33/33**, 0 warnings both configs. Frozen
> binary under test: **Debug `d59ac3f5759158b87cfe0ca0c6d3ebf11a47c716df8d7fe3d4b37a40763367bd`**
> / **Release `2af4fd3842635a441325ef4fe9422ed8fc65d75292b6441c608ffbaffc42ea5a`**.
> Hardware Gate 1 remaining items: printer session open (no printer yet);
> counter checklist pending. No tag. Nothing older below is the frozen binary
> — the history is kept only as the re-freeze log.
>
> Push state: `main` is pushed to `origin/main` (github.com/gordonTintin/POSApp)
> as of 2026-12-17 — all commits up to this tip are public. No tag: v1.0.0
> stays deferred for the Stage 26.5 tax arc per `release-criteria.md`. The
> pre-squash tip `5ffe1d5` remains code-identical to the squashed root
> `fa41ea7` (`git diff --stat archive/pre-push main -- src/ tests/ schema.sql
> CMakeLists.txt` is empty except the 26.x UI changes listed below).
>
> Note (frozen Debug hash): the first frozen record of this tip listed Debug
> `b328f68e…26ba`; that binary was linked before the stale CWD
> `pos_ui.lib`/`pos_core.lib` purge (same class as the LNK1168 rule — a build
> environment silently feeding the output). The correct final Debug binary is
> `d59ac3f5…367bd` (Release unchanged at `2af4fd38…42ea5a`); the full gate
> suite (33/33 ×2, console probe, layout probe, type-ahead probe) was re-run
> on the final binaries.

## Stage 26.1 / 26.2 UI rebuild (re-freeze)

| Sub-stage | Commit | Change |
|---|---|---|
| 26.1 | `c674f12` | Settings page regrouped (Shop / Receipt / Business day / Inventory / Exports as section rows in one table; currency_label surfaced as "Currency label" with a live preview; `default_tax_bps` hidden as a dead setting — ui-plan.md TODO; `schema_version` shown read-only in Database). Checkout: per-cart-line tax label (`Zero-rated` / `VAT 16%`) and the totals + post-sale tax rows show the cart's own rate via `ui::tax_label`. `src/ui/` only. |
| 26.2 | `40da09d` | Checkout: known `record_sale` refusals become cashier-readable sentences (raw string logged only); per-field clear buttons (Discount / Tendered); Clear-cart tooltip (disabled while empty) + clears the search buffer; cached type-ahead under the manual search box (per-keystroke filter over the existing `stock_rows_` cache — zero new repository calls; barcode field / scanner Enter terminator untouched; checkout page now refreshes the stock cache on navigation). KSh major-unit inputs at the UI boundary (Discount, Tendered, customer credit limit, payment/reversal amounts) via `ui::major_to_cents` / `ui::cents_to_major` — stored unit stays int64 minor units; **no `src/db` change**. One documented hotkey-test literal (`"500"`→`"5"`) keeps the tender-below-total guard case valid under KSh parsing. `src/hardware/` untouched. |

Stage 26.2 frozen binary (tip `40da09d`):

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | d59ac3f5759158b87cfe0ca0c6d3ebf11a47c716df8d7fe3d4b37a40763367bd |
| Release `pos_app.exe` | 2af4fd3842635a441325ef4fe9422ed8fc65d75292b6441c608ffbaffc42ea5a |

Probe: five sizes × two scales — every page reachable, `##page_content`
ScrollMax.y = 0 throughout (pages never scroll; the Settings table scrolls
inside itself when it exceeds the viewport), modals inside viewport at
1280×720/1280×800 both scales. Console probe clean (zero conflicting-ID /
Programmer-error lines). Type-ahead probe green (match list over the stock
cache, capped at 8, active products only, empty query hides the list,
selection adds via the existing path, barcode field untouched).
`git diff src/hardware/` empty (receipt bytes unchanged); `stage35_pdf_receipt`
green; `stage32_acceptance_run` green in both configs; 33/33 CTest both
configs. `git diff fa41ea7 -- src/db src/core src/hardware schema.sql` is
empty — 26.1/26.2 are pure UI.

(Stage 26.4 did not re-freeze — tests + docs only, no `src/` change, so the 26.2 hashes above stand for it.)

Stage 26.5a frozen binary (tip `99eb727`):

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 67DE6ECA1CBEDB751E82DB2C7CB155E05F0DF29862537BFB435D5A7D0818EB47 |
| Release `pos_app.exe` | 87DC9E6C1D1964811ED5A249EC7AADC9DBD242E1501C1F9AB592080C09183751 |

26.5a moved the binary: `src/ui/App.cpp` `apply_shop_settings` pushes `vat_number`/`business_pin` into the receipt header when set, and `settings_page.cpp` adds the VAT-number / Business-PIN rows. Probe re-run on the new binary: five sizes × two scales — **LAYOUT PROBE OK**, every page reachable, `##page_content` ScrollMax.y = 0, modals inside viewport; console probe clean (zero conflicting-ID / Programmer-error lines). CTest 33/33 both configs, 0 warnings; `stage35_pdf_receipt` green and now asserts the VAT No./PIN lines print when set and are absent (no dangling label) when empty; `stage32_acceptance_run` green on the corrected anchors. `git diff src/hardware/` empty — the renderer is unchanged; receipt bytes differ only because the corrected numbers and the new VAT header lines changed.

## Stage 25 DPI / resolution calibration + dashboard overflow (re-freeze)

| Sub-stage | Commit | Change |
|---|---|---|
| 25-1 | `5ffe1d5` | One DPI scale at init (`SDL_GetDisplayDPI`/96 when the window is not SDL-HiDPI; `POS_DPI_SCALE` env override); `style.ScaleAllSizes(scale)` once + fonts loaded at base*scale (no FontGlobalScale); header/rail/card padding/radius and `smart_table_height` scale via the same factor. `##page_content` stays NoScrollbar. Logs `POS: dpi_scale = …`. |
| 25-2 | `5ffe1d5` | Dashboard: hero KPI row pinned, rest in `##dash_grid` scrolling child (bounded, internal scroll). Checkout: `##checkout_left` (scan/search + quick-pick + cart) scrolling child; right payment column `##checkout_right` bounded child with totals + Complete sale. Pages that overflowed at 1280×720 @1.5 (Categories, Payments, Reports, MyAccount) wrapped in `BeginPageBody`/`EndPageBody` bounded child. |
| 25-3 | `5ffe1d5` | `smart_table_height` clamps `reserve` to ≤ 60% of available height so a big reserve on a 720p viewport shrinks the table rather than collapsing it. Probe sizes 1280×720 / 1280×800 / 1024×720 / 1600×900 / 2560×1440 at scale 1.0 and 1.5. |

Stage 25 frozen binary (tip `5ffe1d5`):

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | b62cd1959e7d3af4c0cbac27e57fe65b8f670679fe30ca7d4c16c37d4ec1984b |
| Release `pos_app.exe` | ba41da40eb891d17c55f2cf32e1e3855d5a75ce321b0a0e1b50a66657df5ed0e |

Probe: five sizes × two scales — every page reachable (fits or bounded scroll
child), ScrollMax.y = 0 on `##page_content` throughout (pages never scroll);
modals inside viewport at 1280×800 both scales. Real run logs
`POS: dpi_scale = 1.00 (window 1280x800, drawable 1280x800, hidpi=0)` and with
`POS_DPI_SCALE=1.5` `dpi_scale = 1.50`. Console probe 21 lines, zero
conflicting-ID/Programmer errors. `git diff 74f6b04 -- src/hardware tests` empty;
`stage35_pdf_receipt` green; `stage32_acceptance_run` 41 checks 0 failures.

## Stage 24 layout fixes (re-freeze)

| Sub-stage | Commit | Change |
|---|---|---|
| 24-1 | `b6b1582` | `BeginSmallModal` centres on the main viewport with a 0.5/0.5 pivot, re-centres every frame (Always), width clamped to 45% of display; probe hooks (`test_open_modal_for_probe`). |
| 24-2..24-4 | `2c5b36d` | Page never scrolls: `##page_content` is `NoScrollbar | NoScrollWithMouse`; `metric_card`/`BeginCard` and `state_banner` auto-height (`ImGuiChildFlags_AutoResizeY`) so KPI rows / banners no longer fill the rest of the page; `smart_table_height(rows, compact, reserve)` reserves room for the panels below the table (inventory adjustment, sales void, etc.); Checkout `##totals` card auto-heights (was filling the cell and stretching the split row), cart table gets the remaining height with internal scroll; Reports two-column detail layout (Cash view + Tender breakdown | Export pinned + By cashier); Settings table smart-scroll with reserve. |

Stage 24 frozen binary (tip `2c5b36d`):

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 2ae0314440c8228e30e80d72232257adc520595be82c8b9aa89ff9c26a51fb48 |
| Release `pos_app.exe` | e8fc2e792d2313604b1078b7a49e8762f4d35030b2241776f1cdb7af74881bc2 |

Probe: layout probe 1280×800 / 1024×720 / 1600×900 — all 20 pages ScrollMax.y = 0
at all three sizes; every small modal (customer, product, category, supplier,
payment, expense, reminder) rect inside the viewport; Complete sale bottom
y=550 and Export CSV bottom y=231 at 1280×800 (inside). Console probe 21 lines
(20 page markers + done), zero conflicting-ID / Programmer error lines.
`git diff 254ce9d..HEAD -- src/hardware tests` empty; `stage35_pdf_receipt`
green.

## Stage 23 ship-blocker UI fixes (re-freeze)

| Sub-stage | Commit | Change |
|---|---|---|
| 23-1 | `c73dd92` | New customer opens the shared small modal (`BeginSmallModal`, `customer_form_visible_`); card helpers (`metric_card`, `BeginCard`) PushID a monotonic suffix so 4 cards in one row no longer collide (`##metriccard`/`##hero`) — fixes Reports + Dashboard conflicting-ID overlay. |
| 23-2 | `eb3d9bc` | Palette values (`accent_hi #1748DB`, `accent_lo #123DB8`, `text_dim #475569`, `text_faint #94A3B8`, `neutral #64748B`); body face Medium (Inter 18pt Medium; falls back to Regular); Vista buttons globally in `apply_theme()` (white fill, #C7CBD4 border, #EEF2FF hover, accent-tint active, 6px radius) + `PrimaryButton()` for Sign in / Complete sale / create-save. |
| 23-3 | `86afa58` | `kSmartTableFlags` + `smart_table_height(rows)` content-driven height; adopted in inventory, sales, payments, expenses, due reminders, users, activity log, customers, purchase orders, supplier bills, transfers, bulk import. |
| 23-4 | `8e21305` | `BeginSmallModal(id, width)` wrapper (centered on appearing, width clamped to min(fixed, 45% of viewport), auto-height); adopted by payment, expense, reminder, product, category, supplier forms; `ConfirmDialog` unchanged. |
| 23-5 | `6c18002` | Checkout quick-pick tile strip above the cart: `dash_top_items_` (14-day top sellers) with stock-capped inventory fallback + caption; click goes through `submit_code(sku)` -> `add_to_cart`; `go_to(Checkout)` marks `dash_dirty_`/`stock_dirty_`. |

Stage 23 frozen binary (tip `6c18002`):

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 8e9b90766d50d9aacf95a8d6b1cf41e2bcaf01ced6edd9a790e5a6af9596ca3a |
| Release `pos_app.exe` | 24c1b1a4821f0fba9ae26be9253c57aeb09b4060bba2abc8e914a73435915a28 |

Probe: headless render probe 1280×800 / 1024×720 / 1600×900 — all 20 pages render,
viewport tracks `io.DisplaySize` at each size, no ImGui assertion. Console probe
(per-page loop, stderr capture): 21 lines, all `--- page <name> ok` markers +
`CONSOLE PROBE DONE`, zero `conflicting ID` / `Programmer error` lines.
`git diff 254ce9d..HEAD -- src/hardware tests` empty; `stage35_pdf_receipt`
green; `stage32_acceptance_run` 41 checks 0 failures.

## Stage 22 ship-ready UI finish (re-freeze)

| Sub-stage | Commit | Change |
|---|---|---|
| 22-1 | `3054b59` | Window resize: `io.DisplaySize` from `SDL_GL_GetDrawableSize` each frame + `glViewport` from the same drawable size; login card centering clamped for short viewports. |
| 22-2 | `d4b6158` | Side rail: 210 px labeled frosted-pill rows (icon + label inside one rounded pill; layered alpha fills, no backdrop blur — true blur is post-ship). Active = accent @0.16 fill + 0.40 border + accent-dark text + 3 px bar; hover = white @0.72 fill + border; idle = text_dim. Manager-only pills stay disabled; PIN-change lock disables the rail. |
| 22-3 | `b03791e` | Dashboard: best-days ranked table (Day / Gross / Txn / Avg basket / per-row bar) over the existing 14-day window; 14-day sales-analysis bar chart with hover tooltip already present from theme-4; zero-sales "no sales yet" unchanged. No new query, no repository method. |

Stage 22 frozen binary (tip `b03791e`):

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 1fd21676796e3f88265e2f399e4f46a23d263fd53a3d921b5d1b8e81237dea7b |
| Release `pos_app.exe` | d3ea193d2bcaeb1fa65eb1634bda785d776febc2222d2f751dee1592b936f957 |

Probe: headless render probe 1280×800 / 1024×720 / 1600×900 — all 20 pages render
geometry, viewport tracks `io.DisplaySize` at each size, no ImGui assertion.
`git diff src/hardware/` empty; `stage35_pdf_receipt` green (PDF not
hash-stable by construction — see `invariants-and-tests.md`).

## Freeze history (the binary under test is the TIP STATE table above)

The freeze moved through seven re-records during Stage 21; the run-sheet
(`hardware-session-runsheet.md`) tracks the tip hash, so the hardware session
always tests `eea0915d…7433b` (Release) unless a later commit moves the freeze
again. `443fc9c` (pre-theme) and `78691e9` (theme-6) are **not** the binary
under test.

## Stage 21 (1x-theme) re-freezes

Each sub-stage below re-records both hashes after Debug+Release builds with 0 warnings, CTest green, and `stage35_pdf_receipt` green + empty `src/hardware/` diff (ESC/POS bytes unchanged; the PDF hash is not stable by construction — see `invariants-and-tests.md`).

### 1x-theme-1 — Light tokens, layout primitives, clear color
| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 1e65beaca9f1bd2920c926b5bae55984339c5fa0427b712b3d9d6507f6768401 |
| Release `pos_app.exe` | 5de91d899f293b73872f453df0766b18e978cc39171edcca014bfc927013bfa6 |

### 1x-theme-2 — Shell: slim icon rail + top header
| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 42039dc51a9633e65c8dd9ccdcfc10219b5e023090608358ca7b4fa7cc5a7d0d |
| Release `pos_app.exe` | f26e5f11cedaf30fcc5bdd576d1e1e37a50e9e23474e93029944dc6ffb971ba9 |

### 1x-theme-3 — Font loading (safe lifetime)
| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 9342ffce2840e90f5809c761edecf8a5ce8449ae2e4145a620814e8207ce5d3e |
| Release `pos_app.exe` | 28f0553aa53cbe35b1f910f6aa340136be9dc6543928b5a0dbd78403f7e042d6 |

### 1x-theme-4 — Dashboard analytics redesign
| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 1ec905a10133b23c6bdc24ce284eddbc9246773fa3f75e10b251e905a681b909 |
| Release `pos_app.exe` | f31a952c1821c9fb489da8c1170abee2dbb6527520c91d424af65f832d508516 |

### 1x-theme-5 — Checkout post-sale + completed-sales listing
| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 2487e6060ce211a5e4441b9907aa5d9d3e47d12d8181e59062bdf1d28bce3484 |
| Release `pos_app.exe` | 8afa91eb82c1cc5b01f8ddd70e702c214967d89a7e693bff1a6f1340fd5f54ec |

### 1x-theme-6 — Polish/clipping + remaining-page consistency
| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | c93e506f1d603313e2fc723d624978615e858e535821d74eb0cee41157bf0188 |
| Release `pos_app.exe` | 62f890d19a04113a2b19d2a3610d3bee2e1e2c427e3c8dd57b77b6bf51640dc8 |

### Stage 21 close-out — date-boundary test fix + Payments/PO height sweep
The test-fix commit changed only `tests/` (and the sweep below touched `src/ui/pages/payments_page.cpp` + `purchase_orders_page.cpp`, so `pos_app.exe` changed once more). 33/33 CTest in Debug and Release at 01:2x EAT, and again with `TZ=Pacific/Honolulu` and `TZ=Asia/Tokyo`; `stage35_pdf_receipt` passes. `src/hardware/` has no diff (renderer bytes unchanged); note `tests/pdf_out/receipt.pdf` itself is not hash-stable across runs because the fixture receipt_no embeds the current UTC second.

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 401a3ae586730239a6f62b58fa6bf220a4e3fb278f1810a5572b22e8fa928041 |
| Release `pos_app.exe` | eea0915d81deb2d1c0338a61155b8f870abf1b8485dfacf77048d7b8c8d7433b |
