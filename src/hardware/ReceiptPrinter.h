#pragma once

// Raw ESC/POS delivery to a Windows printer.
//
// `printer_path` is the printer name as Windows knows it (as shown in
// "Printers & scanners"), or a UNC/port path such as \\localhost\POS58 or
// LPT1:. The bytes are written through the spooler's RAW datatype so no driver
// reformats them; the receipt must already be in `format_receipt_escpos()` form.
//
// The function never throws: printing is best-effort at the point of sale and a
// failed print must not lose a completed sale, so the failure is reported.

#include <string>

namespace pos::hardware {

struct PrintResult {
    bool        ok = false;
    std::string error;   // empty on success
};

// True when the platform can print at all (always true on Windows).
bool printing_available();

// Sends `bytes` to `printer_path` as raw data. Returns ok=false (with a
// human-readable error) when the printer is unset, cannot be opened, or the
// write fails. Never partially reports success. It never writes a file: the
// file fallback lives in print_with_fallback().
PrintResult print_raw(const std::string& printer_path, const std::string& bytes);

// Prints through print_raw() and, when the printer is unset
// ("no printer configured …") or the spooler refuses it, writes the same bytes
// to `dir/<name>.escpos` instead. The directory is created if missing.
//
// `ok` is true when either path delivered the bytes; `printed` says whether the
// spooler accepted them; `file` is the fallback path written; `printer_error`
// carries print_raw's message; `error` is set only when both paths failed.
struct PrintOutput {
    bool        ok = false;
    bool        printed = false;      // spooler accepted the bytes
    std::string file;                 // file written on the fallback path ("" = none)
    std::string printer_error;        // print_raw's message when it failed
    std::string error;                // set only when nothing was delivered
};
PrintOutput print_with_fallback(const std::string& printer_path, const std::string& dir,
                                const std::string& name, const std::string& bytes);

} // namespace pos::hardware
