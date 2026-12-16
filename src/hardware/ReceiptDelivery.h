#pragma once

// Stage 20 Phase 3a: the receipt output fallback chain, in one pure function.
//
//   printer configured and reachable -> printed (the ESC/POS bytes)
//   else receipt_pdf_path set        -> PDF written there
//   else receipt_path set            -> raw .escpos file written there
//   else                             -> "no output configured"
//
// Each configured path is attempted in order and the outcome is reported, so the
// UI can say exactly what happened. No database access here: the caller reads
// the settings and passes them in, which makes the chain testable with temp
// directories and no ImGui or DB.

#include <string>

namespace pos::hardware {

struct ReceiptOutput {
    bool        printed           = false;   // the spooler accepted the ESC/POS
    std::string pdf_file;                    // PDF written ("" = none)
    std::string raw_file;                    // .escpos written ("" = none)
    std::string printer_error;               // print_raw's message when it failed
    std::string error;                       // set only when nothing was delivered
    std::string message;                     // the sentence the UI shows
};

// `escpos` is the exact byte stream from format_receipt_escpos(); `pdf` the file
// bytes from format_receipt_pdf(). `file_stem` must be filesystem-safe.
ReceiptOutput deliver_receipt(const std::string& printer_path, const std::string& pdf_dir,
                             const std::string& raw_dir, const std::string& file_stem,
                             const std::string& escpos, const std::string& pdf);

} // namespace pos::hardware
