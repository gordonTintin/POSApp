# Release note — POSApp v1.0.0 (proposed)

> Status: **proposed**. The `v1.0.0` tag is **deferred for the Stage 26 tax
> change** (KES / optional tax / VAT receipt fields) — see
> `release-criteria.md`. This note is the paragraph to attach to the tag
> once it is created, and the public "what ships / what does not" statement
> until then.

**POSApp v1.0.0** is an offline-first Windows point-of-sale desktop
application for an electrical retail shop: C++17, SQLite3 ACID ledger with
integer minor-unit money, SDL2 + Dear ImGui UI, and read-only Python
analytics. It ships with the shop's real catalog loaded (50 products, 877
units), a 41-check scripted acceptance run, a 33-test CTest suite green in
Debug and Release with a three-timezone business-day proof, and PDF receipts
verified field-by-field against the ESC/POS output.

**Printing is not yet tested on hardware.** Receipt output is verified as a
PDF file (`receipt_pdf_path`) and as an ESC/POS file fallback
(`receipt_path`); the paper printer path (raw spooler to
`printer_path`) has only been verified to fail cleanly. An ESC/POS printer
was never attached to the development machine, so Gate 1 (the physical
printer session) is open and named as the first post-ship step.

**Explicitly not in this release** (deferred list, unchanged):

1. **B3 fractional units** — first post-1.0.0 item; `_per_m` SKUs still used.
2. **B2 per-location cost** — deferred.
3. **Reversal-store unification** — deferred.
4. **C6 multi-location UI** — deferred (one location-aware page only: Transfers).
5. **A2 hold/park** — deferred.
6. **Option B seam split** — deferred.
7. **C7 stronger hashing** — deferred.
8. **C8 settings audit detail** — deferred.
9. **Demo-seed removal** — deferred.
10. **Category rollup on Dashboard** — deferred to the first post-theme
    repository pass.

The default manager account is `admin` / PIN `1234` — a known default, not a
real credential; the seeded admin is forced to change it on first sign-in.
