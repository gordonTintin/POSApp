#pragma once

// Minimal in-tree barcode encoder for shelf labels.
//
// Approach: **Code 128, subset B** (printable ASCII 32..126), encoded as the
// ESC/POS `GS k 73 <n> <{B + codepoints>` byte form. This avoids pulling a new
// vcpkg dependency, which the Stage 18 brief requires asking about; Code 128B
// covers every barcode a supplier will put on an electrical part (letters,
// digits and punctuation) and the printer computes the check character and
// renders the human-readable text itself.
//
// The encoder is pure and covered by tests, so a label can be produced without a
// printer.

#include <string>

namespace pos::hardware {

// Barcode symbology used by label printing.
enum class BarcodeSymbology {
    Code128B,
    None,          // no barcode to print (e.g. the product has none)
};

struct EncodedBarcode {
    BarcodeSymbology symbology = BarcodeSymbology::None;
    std::string      data;        // the encoded payload for GS k (raw bytes)
    std::string      text;        // human-readable text to print under the bars
    bool             ok = false;
};

// Encodes `raw` as Code 128B. Returns ok=false (symbology None) when the value
// is empty or contains characters outside printable ASCII 32..126.
EncodedBarcode encode_code128b(const std::string& raw);

// Full ESC/POS label for a product: centre, bold name, price, and either the
// barcode (GS k) or the literal placeholder "NO BARCODE". Ends with a line feed
// and a full cut, ready for print_with_fallback().
struct LabelData {
    std::string  name;
    std::int64_t price_cents = 0;
    std::string  barcode;              // may be empty
};

std::string format_label_escpos(const LabelData& label, const std::string& currency_label);

// A known test page for the Settings "Test printer" action: shop name, the
// current date (passed in so the test is deterministic), a sample line and a
// full cut. It goes through the same print_with_fallback() path as a receipt.
std::string format_printer_test_page(const std::string& shop_name, const std::string& date,
                                     const std::string& currency_label);

} // namespace pos::hardware
