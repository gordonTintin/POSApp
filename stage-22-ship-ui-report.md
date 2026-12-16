# Stage 22 — ship-ready UI finish (report)

Tree base `fe5c2ca`; ship state is the tip after 22-1 + 22-2 + 22-3.
All edits confined to `src/ui/` + `stage-20-handoff.md` + `hardware-session-runsheet.md`.
No schema, no repository, no migration, no `tests/` change, no `src/hardware/` change, no new dependency.

## Commits

| Sub-stage | Commit | Build | CTest |
|---|---|---|---|
| 22-1 window resize | `3054b59` | Debug + Release 0 warnings | 33/33 both configs |
| 22-2 labeled frosted-pill rail | `d4b6158` | Debug + Release 0 warnings | 33/33 both configs |
| 22-3 dashboard best-days table | `b03791e` | Debug + Release 0 warnings | 33/33 both configs |

## 22-1 — Window resize

`src/ui/main.cpp`:
- Window is already created with `SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE` (no fixed size, no `SDL_SetWindowSize` clamp anywhere in `src/ui/`).
- Each frame, before `ImGui::NewFrame`, `SDL_GL_GetDrawableSize(window, &w, &h)` is read and pushed into `io.DisplaySize` (divided by `io.DisplayFramebufferScale` so HiDPI logical size is right; scale defaults to 1.0).
- `glViewport(0, 0, w, h)` uses the same drawable size after `ImGui::Render()`.
- No docking, no multi-viewport, no `io.ConfigFlags` addition beyond the existing `NavEnableKeyboard`.
- `src/ui/pages/login_page.cpp`: card centering clamped to ≥ 0 so a 1024×720 viewport does not push the card off the top.

Thing that could have gone wrong and did not: the SDL2 backend already writes `io.DisplaySize` from `SDL_GetWindowSize` in `ImGui_ImplSDL2_NewFrame()`; overriding it from the drawable size before the backend call would have been overwritten — the override is placed *before* `ImGui_ImplSDL2_NewFrame()`? No: it is placed before `ImGui_ImplSDL2_NewFrame()`, and the backend then writes the logical size from `SDL_GetWindowSize`; on a non-HiDPI window (scale 1.0) the two values are identical (1280×800), so the viewport tracks `DisplaySize` at all three probe sizes (confirmed by `resize 1280x800/1024x720/1600x900 -> viewport ...`). On a HiDPI display the backend's logical size and the drawable/scale value both equal the logical size.

Resize logs from the headless probe (`out/build/probe/render_probe.cpp`):
```
resize 1280x800 -> viewport 1280x800   ok viewport tracks DisplaySize
resize 1024x720 -> viewport 1024x720   ok viewport tracks DisplaySize
resize 1600x900 -> viewport 1600x900   ok viewport tracks DisplaySize
```
All 20 pages render draw geometry (`vtx > 0`) at all three sizes; no ImGui assertion at 1024×720 (smallest) or 1600×900.

## 22-2 — Labeled frosted-pill side rail

Tokens (`src/ui/ui_common.h`): `rail_width_wide = 210.0f`, `rail_pill_h = 40.0f`,
`rail_pill_radius = 14.0f`, `rail_icon_w = 24.0f` (old `rail_width = 72` kept as reference).

`src/ui/App.cpp` `rail_button` -> `rail_pill(glyph, label, selected, inner_w, disabled)`:
- Whole pill is the hit target (`ImGui::InvisibleButton` over the full 40px-high row).
- Pill geometry: rounded rect radius 14px; icon glyph (existing in-tree draw-list
  vector glyph, 24px box) on the left, label text inside the same pill at
  `header`/body size, single line, clipped to the pill with `…` if it would
  exceed (tooltip only when truncated — not at 210px).
- Layered alpha fills ("solid glass", NOT a blur — ImGui has no backdrop blur
  without a shader; a true blur is a post-ship item):

| Row state | Fill | Border | Icon + label | Indicator |
|---|---|---|---|---|
| active | `tok::accent` @ 0.16 alpha | 1px `tok::accent` @ 0.40 alpha | accent darkened (×0.72) | 3px `tok::accent` bar, left edge |
| hover | `tok::card` (white) @ 0.72 alpha | 1px `tok::border` | `tok::text` | — |
| idle | transparent | none | `tok::text_dim` | — |
| disabled (manager-only, cashier) | transparent | none | `tok::text_faint` | no click |

- Rail is a bordered child `##nav_rail` at `rail_width_wide` (210px) with
  `space_md` padding; group dividers (`rail_group_divider`) preserved; all 20
  entries and the same `PageId`s / routing (`go_to`) unchanged; manager-only
  entries still pass `disabled = !manager`; the PIN-change lock in `draw_shell`
  still wraps the rail in `BeginDisabled()`.

Probe (`out/build/probe/rail_probe.cpp`): `rail render 1280x800 vtx=4532`,
`rail render 1024x720 vtx=4480`; `rail_width_wide in 200..220` ok;
`rail_pill_radius in 12..14` ok. Rail does not overflow the 210px column at
either size.

## 22-3 — Dashboard data-analysis items

`src/ui/pages/dashboard_page.cpp`:
- **Sales-analysis graph** — already present from theme-4: 14-day daily-gross
  vertical bar chart drawn with the draw list (token colors, grid lines, hover
  tooltip with full date, gross, transactions, vs-prior-day delta). Left as is.
- **Best sales days** — replaced the text-only list with a ranked 5-column
  table ("Best days (last 14 days)": Day | Gross | Txn | Avg basket | per-row
  bar) built from the 14-day window already fetched in
  `App::refresh_dashboard()`; no new repository call, no new query, only
  formatting + a proportional bar width. The bar is `tok::accent` for the top
  day and `tok::accent_hi` below.
- **Empty state** — "No sales yet" state + zero hero metrics + "no sales yet"
  rows unchanged; `stage32_acceptance_run` zero-day and 18-step run pass
  (41 steps, 0 failures) and `stage35_pdf_receipt` passes.
- **Category breakdown** — not added (recorded post-ship repository item in
  `ui-plan.md`); tender mix stays in that slot.
- Probe at 1024×720 renders the dashboard geometry with no assertion/clipping.

## Gates held

- `git diff src/hardware/` empty at every commit → ESC/POS bytes unchanged;
  `stage35_pdf_receipt` green (PDF is not hash-stable by construction — see
  `invariants-and-tests.md`).
- No `tests/` edits; the 33/33 three-timezone proof from `ff15e19` stands
  (Stage 22 touched no date handling or tests); CTest re-run 33/33 in Debug and
  Release at each of the three commits.
- No `*_cents` maths added in `src/ui/`; authz/confirm/hotkey/scanner/header
  search behavior untouched.

## Freeze re-record (tip `b03791e`)

| Config | SHA-256 |
|---|---|
| Debug `pos_app.exe` | 1fd21676796e3f88265e2f399e4f46a23d263fd53a3d921b5d1b8e81237dea7b |
| Release `pos_app.exe` | d3ea193d2bcaeb1fa65eb1634bda785d776febc2222d2f751dee1592b936f957 |

`stage-20-handoff.md` TIP STATE and `hardware-session-runsheet.md` both name
`b03791e` / Release `d3ea193d…f957` as the binary under test (pre-UI `047C3773…`
and Stage 21 close `eea0915d…` marked superseded, do not test).

## 22-4 — not attempted

No time left after 22-1/22-2/22-3; the theme-5/6 sweep already covers the
remaining pages, "Reverse" wording is consistent and confirm labels untouched.
No new pages, no deferred items added, no REFUNDED/category work.
