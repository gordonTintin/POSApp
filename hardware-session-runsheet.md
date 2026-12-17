# Hardware session run-sheet — Gate 1 (printer)

**Reconstructed at Stage 21 close-out**: no earlier `hardware-session-runsheet.md`
existed in the tree or git history. This is the run-sheet for the physical
printer session; it is the document that must name the binary under test.

## Binary under test (must track the freeze)

| Field | Value |
|---|---|
| Built at commit | `99eb727` (Stage 26.5a) |
| Config | Release |
| Hash (SHA-256) | `87DC9E6C1D1964811ED5A249EC7AADC9DBD242E1501C1F9AB592080C09183751` |
| File | `out/build/x64-release/pos_app.exe` |
| Debug hash (same commit) | `67DE6ECA1CBEDB751E82DB2C7CB155E05F0DF29862537BFB435D5A7D0818EB47` |
| Superseded | `047C3773...B2FC2` (pre-theme), `eea0915d...7433b` (Stage 21), `d3ea193d...f957` (Stage 22), `24c1b1a4...5a28` (Stage 23), `e8fc2e79...1bc2` (Stage 24), `ba41da40...ed0e` (Stage 25), `2af4fd38...ea5a` (Stage 26.2) - **do not test** |

Rule from `ui-implementation-gates.md`: **never test an unfrozen tree.** If a
further code change lands before the printer arrives, the freeze moves again
and this table moves with it — re-record the hash in `stage-20-handoff.md`
first, then copy it here. Re-verify before the session:

```
certutil -hashfile out\build\x64-release\pos_app.exe SHA256
```

The output must equal `87DC9E6C...3751`.

## Preconditions (verify before starting)

- [ ] `git status` clean; on the `v1.0.0` tag (`git describe --tags --exact-match HEAD` = `v1.0.0`).
- [ ] Release `pos_app.exe` SHA-256 matches the table above.
- [ ] Debug and Release CTest 33/33 (`ctest --test-dir out/build/x64-debug`,
      `x64-release`).
- [ ] `stage35_pdf_receipt` green; `git diff src/hardware/` empty.
- [ ] Shop/printer configured in Settings (printer name, shop name, header,
      footer, currency label, low-stock threshold).
- [ ] A scratch DB — do not run the session against production data.

## Session checks

1. **Receipt print** — ring a cash sale (at least 2 lines, one taxed, one
   zero-rated), complete it, `Print receipt` from the post-sale panel; verify
   paper: receipt no, date, cashier, lines, subtotal, discount, tax, total,
   tendered, change, header/footer.
2. **Reprint** — `Reprint` from the post-sale panel and `Print receipt` on the
   Sales / Void page for the same sale; bytes must match the first print.
3. **Voided sale reprint** — void it (manager), reprint; receipt must show
   VOIDED.
4. **Label** — Inventory `Label` for a product; verify name, price, barcode.
5. **Test page** — Settings `Test printer`; verify it prints and the message
   reports success.
6. **ESC/POS bytes** — on an unset/failing printer, bytes go to
   `receipt_path/<file_stem>.escpos`; compare against
   `format_receipt_escpos` output (byte-level).
7. **PDF fallback chain** — if printer fails, PDF lands in the fallback path;
   verify it opens and matches the printed fields.
8. **Counter checklist** — cashier signs in on the frozen binary and rings a
   multi-line sale by scan + keyboard, completes, confirms post-sale panel,
   signs out.

## Result

| Field | Value |
|---|---|
| Date / operator | |
| Binary hash observed | |
| Checks passed / failed | |
| Notes | |
