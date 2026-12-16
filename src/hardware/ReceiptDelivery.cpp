#include "ReceiptDelivery.h"

#include "ReceiptPrinter.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace pos::hardware {
namespace {

bool write_file(const std::string& dir, const std::string& name, const std::string& bytes,
                std::string* out_path, std::string* err) {
    namespace fs = std::filesystem;
    if (bytes.empty()) { *err = "nothing to write"; return false; }
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) { *err = "cannot create directory '" + dir + "': " + ec.message(); return false; }
    const fs::path file = fs::path(dir) / name;
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    if (!f) { *err = "cannot write '" + file.string() + "'"; return false; }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!f) { *err = "write failed for '" + file.string() + "'"; return false; }
    *out_path = file.string();
    return true;
}

} // namespace

ReceiptOutput deliver_receipt(const std::string& printer_path, const std::string& pdf_dir,
                             const std::string& raw_dir, const std::string& file_stem,
                             const std::string& escpos, const std::string& pdf) {
    ReceiptOutput out;

    // 1) The printer, if configured. A configured-but-unreachable printer is not
    //    the end: the chain falls through to PDF / raw file.
    if (!printer_path.empty()) {
        const PrintResult r = print_raw(printer_path, escpos);
        if (r.ok) {
            out.printed = true;
            out.message = "Receipt sent to " + printer_path + ".";
            return out;
        }
        out.printer_error = r.error;
    }

    // 2) PDF, if configured.
    if (!pdf_dir.empty()) {
        std::string err;
        if (write_file(pdf_dir, file_stem + ".pdf", pdf, &out.pdf_file, &err)) {
            out.message = out.printer_error.empty()
                              ? "Receipt saved as PDF: " + out.pdf_file
                              : "No printer available (" + out.printer_error +
                                    "); receipt saved as PDF: " + out.pdf_file;
            return out;
        }
        out.error = err;
        return out;
    }

    // 3) Raw .escpos file, if configured.
    if (!raw_dir.empty()) {
        std::string err;
        if (write_file(raw_dir, file_stem + ".escpos", escpos, &out.raw_file, &err)) {
            out.message = out.printer_error.empty()
                              ? "Receipt saved to " + out.raw_file
                              : "No printer available (" + out.printer_error +
                                    "); receipt saved to " + out.raw_file;
            return out;
        }
        out.error = err;
        return out;
    }

    // 4) Nothing configured.
    out.error = "no output configured (set printer_path, receipt_pdf_path or receipt_path)";
    out.message = out.error;
    return out;
}

} // namespace pos::hardware
