# Pre-ship checklist — POSApp v1.0.0

> One page. Do A, then B, then C, then D. If anything in A or F is red, stop and
> fix before tagging.

Consolidates — does not replace — `stage-20-handoff.md` (TIP STATE),
`hardware-session-runsheet.md`, `release-note-v1.0.0-proposed.md`,
`invariants-and-tests.md`, and `ui-implementation-gates.md`. Each line names
the document that proves it.

## A. Before you tag — five minutes, machine check

- [ ] **Frozen binary.** Release `out/build/x64-release/pos_app.exe` SHA-256
      equals `d3ea193d2bcaeb1fa65eb1634bda785d776febc2222d2f751dee1592b936f957`
      (`certutil -hashfile out\build\x64-release\pos_app.exe SHA256`) as
      recorded in `stage-20-handoff.md` TIP STATE and
      `hardware-session-runsheet.md`. **If the hash differs, stop** — the build
      moved; re-hash and update both files before shipping.
- [ ] **Tip.** `git rev-parse --short HEAD` = `254ce9d` (or `b03791e` if you tag
      before the docs commit); `git status` clean, no untagged local changes.
- [ ] **Production DB is the catalog DB.** `%LOCALAPPDATA%\POSApp\pos_data.db`:
      50 active products, 877 units, 352,405 value; backup beside it at
      `pos_data.db.bak-20261214-1024` (recovery path).
- [ ] **Production PIN state.** `must_change_pin = 1` on the production admin
      row and the shop holds the PIN. First sign-in will ask to change it
      again — expected (flag was set after the last change); see
      `stage-20-handoff.md`, "Production PIN state at handoff."
- [ ] **Suite.** Debug 33/33, Release 33/33, 0 warnings at the tip
      (`ctest --test-dir out/build/x64-debug`, `out/build/x64-release`).
      Re-run if the last run predates the docs commit — it is cheap.
      Three-timezone 33/33 proof stands from `ff15e19`
      (`stage-21-closeout-report.md`).

## B. The gate you are shipping with open — state it, do not hide it

- [ ] **Gate 1 (printer hardware test) is OPEN.** No printer attached, nothing
      claimed. Verified receipt output is PDF (`receipt_pdf_path`) and ESC/POS
      file fallback (`receipt_path`); the paper printer is untested and is a
      post-ship addition. This is a decision for the five-hour ship window,
      not an oversight — recorded in `release-note-v1.0.0-proposed.md`.
- [ ] **Gate 2 (counter checklist)** is pending the shop session — to be signed
      at the shop machine after first sign-in (see
      `hardware-session-runsheet.md`).

## C. Tag — one command, then stop

- [ ] Tag on the tip, no push (no remote):

      git tag -a v1.0.0 -m "<the release-note paragraph>"

  Use the paragraph from `release-note-v1.0.0-proposed.md`. Confirm with
  `git tag -n` that the note carries: the printer-untested sentence AND the
  deferred items (B3 fractional units — first post-1.0.0; B2 per-location
  cost; reversal-store unification; C6 multi-location UI; A2 hold/park;
  Option B seam split; C7 stronger hashing; C8 settings audit detail;
  demo-seed removal; category rollup).
- [ ] If you decide **not** to tag until the printer is tested: write the
      decision in one line to `release-criteria.md` —
      `tag deferred until Gate 1; shop running untagged build d3ea193d…f957`.
      An untagged build in the shop is acceptable only if that choice is
      written down.

## D. What the shop is told — three lines

1. Sign in as admin with the shop's PIN; the first sign-in asks to change it
   (expected — the flag was set after the last change).
2. The catalog is loaded: 50 electrical items, 877 units, reconciled ledger.
3. Receipts go to PDF and to the ESC/POS file fallback until the printer is
   connected; the printer is a later addition.

## E. What is explicitly NOT in this release — one line each

(From `release-note-v1.0.0-proposed.md` — no surprises.)

1. **B3 fractional units** — first post-1.0.0 item; `_per_m` SKUs still used.
2. **B2 per-location cost** — deferred.
3. **Reversal-store unification** — deferred.
4. **C6 multi-location UI** — deferred.
5. **A2 hold/park** — deferred.
6. **Option B seam split** — deferred.
7. **C7 stronger hashing** — deferred.
8. **C8 settings audit detail** — deferred.
9. **Demo-seed removal** — deferred.
10. **Category rollup on Dashboard** — deferred to the post-theme repository pass.
11. **Paper printer printing** — untested; post-ship addition (Gate 1 open).

## F. If something is red at any step above

- **Hash mismatch** → stop; re-hash, update `stage-20-handoff.md` TIP STATE and
  `hardware-session-runsheet.md`, re-check the suite, then resume.
- **Suite not 33/33** → stop; do **not** tag. A red suite at ship is never a
  five-minute fix.
- **Production DB missing the catalog or the backup** → stop; the backup
  `pos_data.db.bak-20261214-1024` is the recovery path.
- **Printer arrived in the last hour** → run `hardware-session-runsheet.md`
  against the frozen binary before tagging; if it passes, Gate 1 closes and the
  release note's printer sentence changes; if it fails, tag stays deferred as
  in step C.
