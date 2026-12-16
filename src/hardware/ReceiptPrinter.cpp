#include "ReceiptPrinter.h"

#include <cstddef>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
#include <winspool.h>
#endif

namespace pos::hardware {

bool printing_available() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

#ifdef _WIN32

// Appends the spooler's Win32 error text (and the numeric code) to `prefix`.
static std::string win_error(const std::string& prefix, DWORD code) {
    char* message = nullptr;
    const DWORD len = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&message), 0, nullptr);
    std::string out = prefix + " (Win32 " + std::to_string(code) + ")";
    if (len && message) {
        out += ": ";
        out.append(message, len);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
            out.pop_back();
    }
    if (message) LocalFree(message);
    return out;
}

PrintResult print_raw(const std::string& printer_path, const std::string& bytes) {
    PrintResult result;
    if (printer_path.empty()) {
        result.error = "no printer configured (Settings > printer_path)";
        return result;
    }
    if (bytes.empty()) {
        result.error = "nothing to print";
        return result;
    }

    // OpenPrinterA handles printer names and port names; the spooler resolves
    // "POS58" to the installed queue with the same name.
    HANDLE printer = nullptr;
    if (!OpenPrinterA(const_cast<char*>(printer_path.c_str()), &printer, nullptr) ||
        !printer) {
        result.error = win_error("cannot open printer '" + printer_path + "'", GetLastError());
        return result;
    }

    DOC_INFO_1A doc{};
    doc.pDocName = const_cast<char*>("POS receipt");
    doc.pDatatype = const_cast<char*>("RAW");

    const DWORD started = StartDocPrinterA(printer, 1, reinterpret_cast<LPBYTE>(&doc));
    if (!started) {
        result.error = win_error("cannot start the print job", GetLastError());
        ClosePrinter(printer);
        return result;
    }

    bool ok = StartPagePrinter(printer) != 0;
    if (!ok) result.error = win_error("cannot start the page", GetLastError());

    if (ok) {
        // RawWritePrinter needs a non-const pointer; it does not modify bytes.
        DWORD written = 0;
        const DWORD size = static_cast<DWORD>(bytes.size());
        ok = WritePrinter(printer, const_cast<char*>(bytes.data()), size, &written) != 0 &&
             written == size;
        if (!ok) result.error = win_error("write to printer failed", GetLastError());
        EndPagePrinter(printer);
    }

    if (ok) {
        const DWORD ended = EndDocPrinter(printer);
        if (!ended) {
            result.error = win_error("cannot end the print job", GetLastError());
            ok = false;
        }
    } else {
        // Abort rather than spool a truncated receipt.
        AbortPrinter(printer);
    }

    ClosePrinter(printer);
    result.ok = ok;
    return result;
}

#else

PrintResult print_raw(const std::string&, const std::string&) {
    PrintResult result;
    result.error = "raw printing is only implemented on Windows";
    return result;
}

#endif

PrintOutput print_with_fallback(const std::string& printer_path, const std::string& dir,
                                const std::string& name, const std::string& bytes) {
    namespace fs = std::filesystem;
    PrintOutput out;

    // The printer path is tried first whatever its state; print_raw reports a
    // clear message when it is unset or the queue cannot be opened.
    const PrintResult printed =
        printer_path.empty() ? PrintResult{false, "no printer configured (Settings > printer_path)"}
                             : print_raw(printer_path, bytes);
    if (printed.ok) {
        out.ok = true;
        out.printed = true;
        return out;
    }
    out.printer_error = printed.error;

    if (bytes.empty()) {
        out.error = "nothing to print";
        return out;
    }
    if (dir.empty()) {
        out.error = "no receipt directory configured";
        return out;
    }

    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        out.error = "cannot create receipt directory '" + dir + "': " + ec.message();
        return out;
    }
    const fs::path file = fs::path(dir) / (name + ".escpos");
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    if (!f) {
        out.error = "cannot write receipt file '" + file.string() + "'";
        return out;
    }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!f) {
        out.error = "write failed for receipt file '" + file.string() + "'";
        return out;
    }
    out.ok = true;
    out.printed = false;
    out.file = file.string();
    return out;
}

} // namespace pos::hardware
