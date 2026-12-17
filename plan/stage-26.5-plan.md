# Stage 26.5 — Tax Arc & v1.0.0 Tag Gate: PLAN

Status: SCOPING. 26.4 accepted (100× fixed, anchors re-derived, 33/33 both configs, commit 677f7df, backup pos_data.db.bak-20261217-080015). This stage is the last gate before v1.0.0. Two proof obligations: (a) the tax arc ships, (b) the re-derived anchors still describe the shop's REAL shelf prices — not just internally consistent.

## Three decisions (stated before code — prompt §1/§3)

1. **Gate scope = per-product selector + VAT receipt fields + KES label audit ONLY.** The shop-level `tax_enabled` switch is NOT in the gate commit. Prompt: "Do not bundle the engine branch into the gate commit" / "Ship the gate."
2. **Shop-level tax switch → 26.5b** (own commit + own acceptance run). It is a tax-engine branch (ledger-adjacent): new setting `tax_enabled` (default on); when off, no VAT lines, grand = subtotal − discount. Requires the acceptance run in BOTH states (on: unchanged; off: tax lines absent, totals consistent). It is a policy decision a non-VAT shop makes after it has the till.
3. **VAT receipt field labels:** `vat_number` → **"VAT No."**; `business_pin` → **"PIN"**. Printed only when set. shop_address/shop_phone already surfaced (26.1) — print on the receipt header/footer too if not already. **No occurrence of "KRA"** anywhere (code, seed, receipt) — grep-verified.

## 26.5a — what ships (the tag gate)

- **KES label audit:** confirm `currency_label` is the Kenyan-shilling label on every surface. Post-26.4 surfaces render true scale, so this is a LABEL audit, not a value change. Live value to confirm (26.3 dump showed `ksh`); normalize to `KSh` if that is the shop's chosen label (a settings-row update, backed up first).
- **VAT receipt fields:** new settings `vat_number`, `business_pin` (empty default) → Settings group UI + SettingsRepository allowlist + Migration seed; receipt header/footer template (ESC/POS + PDF + text) prints them ONLY when set, labelled VAT No. / PIN. This touches src/hardware/ (receipt template) — the "bytes unchanged" rule is SUSPENDED for the receipt renderer; proof = byte tests re-run GREEN with the corrected numbers + the intended diff, NOT a fixed hash.
- **Per-product tax selector:** product-form tax input becomes a 16% / 0% selector (tax_rate_bps 1600 / 0) — UI-only, no engine change. The zero-rated path already works and is exercised by the tape fixture.

## 26.5c — CLOSED by the 26.3 audit (do NOT redo)

- Tax engine multiplies the SELLING line total, not cost (production proof: tax 1840 = 11500×1600/10000; on-cost would be 1688).
- Corrected scale: VAT 16.00 on the KSh 100.00 bulb (not 0.16 on 1.00). Acceptance re-derived to it.
- Do NOT re-run the inventory audit in this stage.

## Tag-gate checklist (ALL must be true before v1.0.0)

- [ ] 26.5a committed; Debug + Release 0 warnings; CTest 33/33.
- [ ] Acceptance run RE-RUN on the corrected anchors (not inherited) — anchors describe the shop's real shelf prices (KSh 100.00 bulb, 16.00 VAT, 116.00 total; basket literals 30000/4800/34800/15200; reports 698800). The run must agree with the SHELF, not merely with the code.
- [ ] ESC/POS + PDF byte tests re-run (bytes differ from pre-correction because numbers changed AND VAT fields were added; proof = green + intended renderer diff, not a fixed hash).
- [ ] Console clean; probe five sizes × two scales; page scroll 0; modals inside viewport.
- [ ] `grep -ri "kra" src/ schema.sql` → zero.
- [ ] release-note-v1.0.0-proposed.md KEEPS the printer-untested sentence (Gate 1 open, named) + lists deferred: the original ten, category rollup, remaining KSh inputs (26.2b), the shop-level tax switch (26.5b), points redemption (Stage 27 policy).
- [ ] `git tag -a v1.0.0` on the tip with the release-note paragraph; NO push until gates green.
- [ ] Then `git push origin main` + `git push origin v1.0.0`; post-push check: no .db/.bak/.exe/.pdb in the tree; new commits = src/ui + src/hardware receipt template + docs + tests.
- [ ] Backup kept: pos_data.db.bak-20261217-080015 (26.4 rollback). 26.5a does not touch the production DB except settings inserts/updates (backed up first).

## Stop conditions

- A right-scale row touched by a settings insert.
- An ESC/POS byte test failing for a reason other than the corrected numbers / intended VAT fields.
- A receipt that mentions KRA.
- A tag created before the acceptance run is re-run.

## Stage 26.5b — shop-level tax_enabled (QUEUED, gated behind the v1.0.0 tag; own commit + own two-state acceptance run)
Setting `tax_enabled` (default on; Migration seed + ShopSettings + SettingsRepository + settings_page, same pattern as vat_number). Branch in SalesRepository::record_sale (authoritative); App::compute_totals mirrors. OFF => tax 0/line, grand = subtotal - discount, receipt drops VAT lines, reports adapt from stored tax, historical unaffected, off-state reversals carry tax 0. Matrix — ON: unchanged vs 26.5a (bulb 10000/1600/11600; basket-a 30000/4800/34800; baseline 35240500). OFF: bulb tax 0/total 10000; basket-a 30000/0/30000; no "VAT 16%" receipt line; ledger tax_total=0. Needs stage32 OFF-state variant (tax_total==0, grand==subtotal-discount, no VAT receipt line). Release-note line when shipped: "shop-level tax off shipped in 1.0.1".
