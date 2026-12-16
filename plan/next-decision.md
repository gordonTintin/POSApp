# Next decision — after Stage 21 (1x-theme)

Documents only. No code, no build change, no data change in this prompt.

## Where things stand

- **Tip:** `ff15e19`. Debug + Release **33/33** at three process timezones
  (EAT UTC+3, `TZ=Pacific/Honolulu` UTC−10, `TZ=Asia/Tokyo` UTC+9), 0
  warnings. Release `pos_app.exe` SHA-256 `eea0915d81deb2d1c0338a61155b8f870abf1b8485dfacf77048d7b8c8d7433b`
  (Debug `401a3ae5…928041`). No tag. See `stage-20-handoff.md` top table.
- **Gate 1 (hardware) is still open.** No printer. The theme pass did not
  change that; it moved the freeze seven times (six theme commits + close-out),
  which is exactly what `ui-implementation-gates.md` anticipated and why
  `hardware-session-runsheet.md` must track the tip hash rather than a
  pre-UI one.
- **Stage 21 (1x-theme) is closed:** light palette + tokens, slim icon rail +
  top header, safe-lifetime fonts with vendored Inter/DM Sans, Dashboard
  analytics, Checkout post-sale panel + completed-sales listing, consistency /
  clipping sweep, five stale date-boundary tests pinned to the business day
  (`25488d7`).

## The three options

**(i) Stop and wait for the printer.** The catalog, ledger, acceptance run,
theme, and PDF are done. The only gate left is physical. No further code until
the printer arrives, so the freeze holds and the hardware session tests
`eea0915d…7433b` (Release, built at `ff15e19`).

**(ii) Finish the remaining 1.x functional items** (the ones the theme pass
did not do — see the list below): a small UI-only pass, re-freezing after each
sub-stage and updating the run-sheet hash each time.

**(iii) Start the first post-1.0.0 item, B3 fractional units.** The shop's real
inventory is rolls and metres; the `_per_m` SKUs are a workaround. This is an
arc, not a stage, and it unfreezes the tree for a schema change.

## What is left in the 1.x UI scope (constructive list)

`ui-1x-scope.md` is not present in the tree; this is reconstructed from the
functional gaps the theme pass deliberately did not touch (cosmetic-only scope):

- **1x-1 Checkout**: direct quantity entry on cart lines — today only the
  `+` / `-` buttons adjust quantity (`checkout_page.cpp` ~line 130); add an
  editable quantity field. Keep integer quantity, `*_cents` maths untouched.
- **1x-1 Inventory**: richer filters (e.g. low-stock-only / active-only
  toggles beyond Category / Supplier / Show inactive) and a clear/empty-search
  affordance for the header search.
- **1x-2 / 1x-3 functional items** (if `ui-1x-scope.md` listed page-level
  functional behaviours such as keyboard navigation on lists, per-page
  shortcut hints, or a date-picker helper): none of these were part of the
  cosmetic theme pass and none were added.
- **Not in scope / not touched**: anything that needs a repository query —
  Dashboard category rollup, REFUNDED status (does not exist in schema).

## Deferred list (unchanged, still deferred)

- **B3 fractional units** — first post-1.0.0 item; schema change; rolls/metres.
- **B2 per-location cost** — deferred.
- **Reversal-store unification** — deferred.
- **C6 multi-location UI** — deferred (one location-aware page only: Transfers).
- **A2 hold/park** — deferred.
- **Option B seam split** — deferred.
- **C7 stronger hashing** — deferred.
- **C8 settings audit detail** — deferred.
- **Demo-seed removal** — deferred.
- **Category rollup on Dashboard** — new; read-only `ReportsRepository`
  rollup by category over a window; deferred to the first post-theme
  repository pass (recorded in `ui-plan.md`).

## Recommendation

**Option (i): stop and wait for the printer**, because every further code
commit is another binary to re-hash and another chance for the hardware
session to test something other than what was frozen, and the only open gate
is physical. If the printer is more than a few weeks away, option (ii) is
cheap and waits on nothing, while (iii) waits — B3 unfreezes the tree for a
schema change, which is the one thing not to have in flight when the printer
session finally happens.
