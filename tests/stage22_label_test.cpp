// Stage 18b verification: label / barcode printing.
//
// The barcode is an in-tree Code 128B encoder (no new dependency). A label is
// the same ESC/POS path as a receipt: init, centre, bold name, price with the
// configured currency label, either a Code 128 barcode (GS k 73) or the literal
// "NO BARCODE", and a full cut. With printer_path unset the bytes go to the
// receipt_path file fallback.
//
// Run from the repository root:
//   out\build\x64-debug\stage22_label_test.exe
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/Currency.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "hardware/BarcodeLabel.h"
#include "hardware/ReceiptPrinter.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

void dump_bytes(const std::string& label, const std::string& bytes) {
    std::printf("-- label bytes (%s), %zu bytes, non-printable shown as \\xHH:\n", label.c_str(),
                bytes.size());
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        if (c == '\n') std::printf("\\n\n");
        else if (c >= 32 && c < 127) std::printf("%c", c);
        else std::printf("\\x%02X", c);
    }
    std::printf("\n---\n");
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 18b: label printing --\n");

        // --- encoder ----------------------------------------------------------
        {
            const auto ok = pos::hardware::encode_code128b("6291234500011");
            check(ok.ok && ok.symbology == pos::hardware::BarcodeSymbology::Code128B,
                  "digits encode as Code 128B");
            check(ok.data.rfind("{B", 0) == 0, "the payload starts with the {B subset selector");
            check(ok.data.size() == 13 + 2, "the payload is the 13 characters after the selector");
            const auto empty = pos::hardware::encode_code128b("");
            check(!empty.ok, "an empty barcode does not encode");
            const auto nonascii = pos::hardware::encode_code128b("A\xC3\xA9");
            check(!nonascii.ok, "non-ASCII text does not encode as Code 128B");
        }

        // --- a label with a barcode -------------------------------------------
        const std::string label_bytes = pos::hardware::format_label_escpos(
            {"13A socket", 2450, "6291234500011"}, "KSh");
        dump_bytes("13A socket", label_bytes);
        check(label_bytes.rfind("\x1B\x40", 0) == 0, "label starts with ESC @");
        check(contains(label_bytes, "\x1B\x61\x01"), "label is centred");
        check(contains(label_bytes, "\x1B\x45\x01") && contains(label_bytes, "\x1B\x45\x00"),
              "the name is bold");
        check(contains(label_bytes, "13A socket"), "label contains the product name");
        check(contains(label_bytes, "KSh24.50"), "label price uses the configured currency label");
        check(label_bytes.find("\x1Dh\x49") != std::string::npos, "label carries GS k 73 (Code 128)");
        // GS k 73: one length byte (15 = {B + 13 codepoints), then the payload.
        check(label_bytes.find(std::string("\x1Dh\x49") + "\x0F" + "{B") != std::string::npos,
              "the barcode payload is <len byte 15> {B + 13 codepoints");
        check(contains(label_bytes, "\x1D\x56\x00"), "label ends with a full cut");

        // --- no barcode --------------------------------------------------------
        const std::string no_code = pos::hardware::format_label_escpos(
            {"No code item", 100, ""}, "$");
        dump_bytes("no barcode", no_code);
        check(contains(no_code, "NO BARCODE"), "a product with no barcode prints the placeholder");
        check(no_code.find("\x1Dh\x49") == std::string::npos,
              "no barcode command is emitted for a product without one");
        check(contains(no_code, "No code item") && contains(no_code, "$1.00"),
              "the name and price still print without a barcode");

        // --- printer_path unset -> file fallback ------------------------------
        {
            const std::string dir = (fs::temp_directory_path() / "posapp_18b").string();
            fs::remove_all(dir);
            const auto out = pos::hardware::print_with_fallback("", dir, "label-SKT-13A",
                                                                label_bytes);
            check(out.ok && !out.printed && !out.file.empty() && fs::exists(out.file),
                  "an unset printer routes the label to the file fallback");
            check(out.printer_error.find("no printer configured") != std::string::npos,
                  "the fallback still reports the no-printer reason");
            fs::remove_all(dir);
        }

        std::printf(g_failures == 0 ? "\nALL STAGE 18b CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
