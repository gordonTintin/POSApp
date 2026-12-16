#include "BarcodeLabel.h"

#include "core/Currency.h"

#include <string>

namespace pos::hardware {
namespace {

bool is_printable_ascii(char c) {
    return c >= 32 && c <= 126;
}

} // namespace

EncodedBarcode encode_code128b(const std::string& raw) {
    EncodedBarcode out;
    out.text = raw;
    if (raw.empty()) return out;
    for (char c : raw) {
        if (!is_printable_ascii(c)) return out;
    }
    // GS k 73 (m=73 = Code 128) payload: a code-set selector followed by the
    // Code 128 codepoints. {B (0x7B, 0x42) selects subset B, where each character
    // is encoded as its codepoint (ASCII - 32); the printer computes the check
    // character and renders the bars. Putting the selector in the payload is the
    // form every ESC/POS printer accepts without a separate `GS k` mode byte.
    out.data.reserve(raw.size() + 2);
    out.data.push_back('\x7B');   // {
    out.data.push_back('\x42');   // B
    for (char c : raw) {
        out.data.push_back(static_cast<char>(c - 32));
    }
    out.symbology = BarcodeSymbology::Code128B;
    out.ok = true;
    return out;
}

std::string format_printer_test_page(const std::string& shop_name, const std::string& date,
                                     const std::string& currency_label) {
    std::string out;
    out += "\x1B\x40";                 // init
    out += "\x1B\x61\x01";             // centre
    out += "\x1B\x45\x01";             // bold on
    out += (shop_name.empty() ? std::string("POS") : shop_name) + "\n";
    out += "\x1B\x45\x00";             // bold off
    out += "PRINTER TEST\n";
    out += "Date: " + date + "\n";
    out += "\x1B\x61\x00";             // left
    out += "Sample line  " + pos::core::format_money(1234, currency_label) + "\n";
    out += "\n\n\n\x1D\x56\x00";       // feed + full cut
    return out;
}

std::string format_label_escpos(const LabelData& label, const std::string& currency_label) {
    std::string out;
    out += "\x1B\x40";                 // init
    out += "\x1B\x61\x01";             // centre
    if (!label.name.empty()) {
        out += "\x1B\x45\x01";         // bold on
        out += label.name + "\n";
        out += "\x1B\x45\x00";         // bold off
    }
    out += pos::core::format_money(label.price_cents, currency_label) + "\n";

    const EncodedBarcode code = encode_code128b(label.barcode);
    if (code.ok) {
        // GS k 73: <m=73 Code 128> <n = one-byte payload length> <payload>.
        // n is a single byte (0..255), not a 16-bit length.
        const std::size_t len = code.data.size();
        out += "\x1Dh\x49";
        out += static_cast<char>(len > 255 ? 255 : len);
        out += code.data.substr(0, len > 255 ? 255 : len);
        out += "\n";
    } else {
        out += "NO BARCODE\n";
    }
    out += "\n\n";
    out += "\x1D\x56\x00";             // full cut
    return out;
}

} // namespace pos::hardware
