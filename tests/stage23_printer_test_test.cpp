// Stage 18c verification: the Settings "Test printer" action.
//
// The test page goes through the same print_with_fallback() path as a receipt.
// On this machine there is no printer, so the three printer_path states resolve
// as: unset -> "no printer configured" then the receipt_path file fallback;
// invalid queue -> "cannot open printer … (Win32 1801)" then the fallback; a
// valid queue is not available here to test on hardware.
//
// Run from the repository root:
//   out\build\x64-debug\stage23_printer_test_test.exe
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/Currency.h"
#include "hardware/BarcodeLabel.h"
#include "hardware/ReceiptPrinter.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 18c: printer test action --\n");
        const std::string dir = (fs::temp_directory_path() / "posapp_18c").string();
        fs::remove_all(dir);

        // --- the test page content -------------------------------------------
        const std::string page =
            pos::hardware::format_printer_test_page("Mwangaza Electricals", "2026-12-13", "KSh");
        check(page.rfind("\x1B\x40", 0) == 0, "test page starts with ESC @");
        check(page.find("Mwangaza Electricals") != std::string::npos,
              "test page carries the shop name");
        check(page.find("Date: 2026-12-13") != std::string::npos, "test page carries the date");
        check(page.find("Sample line  KSh12.34") != std::string::npos,
              "test page carries a sample line with the currency label");
        check(page.find("\x1D\x56\x00") != std::string::npos, "test page ends with a full cut");

        // --- state 1: printer_path unset --------------------------------------
        {
            std::printf("printer_path unset:\n");
            const auto out = pos::hardware::print_with_fallback("", dir, "printer-test", page);
            std::printf("  printer_error=[%s]\n  ok=%d printed=%d file=[%s]\n",
                        out.printer_error.c_str(), (int)out.ok, (int)out.printed,
                        out.file.c_str());
            check(out.printer_error.find("no printer configured") != std::string::npos,
                  "unset printer says 'no printer configured' (same as print_raw(\"\"))");
            check(out.ok && !out.printed && fs::exists(out.file),
                  "unset printer falls back to a receipt file, not a crash or a false success");
        }

        // --- state 2: invalid queue -------------------------------------------
        {
            std::printf("invalid queue:\n");
            const auto out = pos::hardware::print_with_fallback("NoSuchReceiptPrinter", dir,
                                                                "printer-test", page);
            std::printf("  printer_error=[%s]\n  ok=%d printed=%d file=[%s]\n",
                        out.printer_error.c_str(), (int)out.ok, (int)out.printed,
                        out.file.c_str());
            check(out.printer_error.find("cannot open printer") != std::string::npos &&
                      out.printer_error.find("Win32 1801") != std::string::npos,
                  "an invalid queue says 'cannot open printer … (Win32 1801)'");
            check(out.ok && !out.printed, "the invalid queue also falls back to a file");
        }

        // --- state 3: valid printer --------------------------------------------
        // No printer is attached to this machine, so the valid-path send is not
        // exercised on hardware; the report records that.
        std::printf("valid printer: not tested (no printer attached to this machine)\n");

        fs::remove_all(dir);
        std::printf(g_failures == 0 ? "\nALL STAGE 18c CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
