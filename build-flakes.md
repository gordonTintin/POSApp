# Build flakes

## LNK1168 — cannot open pos_app.exe for writing (error code 32)

**Rule: close the app before rebuilding.** An open `pos_app.exe` (including
one launched under the Visual Studio debug console) holds the output file and
the linker cannot write it.

### Occurrence — 2026-12-15, Stage 25

A debug `pos_app.exe` (PID 8344) started 21:38 under `VsDebugConsole.exe` (the
user's manual run on the 1440p machine) was still open when Stage 25 was
built:

```
LINK : fatal error LNK1168: cannot open pos_app.exe for writing (error code: 32)
```

Resolution: the process was stopped with the user's approval, then the Debug +
Release build succeeded with 0 warnings. No other action needed.
