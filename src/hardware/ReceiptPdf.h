#pragma once

// Stage 20 Phase 3a: a minimal, text-only PDF receipt renderer.
//
// Why in-tree and not a vcpkg dependency: the project has no PDF library, adding
// one is a licence/size decision that is not needed for a receipt, and a receipt
// is text + rules only. This writer emits an uncompressed PDF 1.4 with the
// base-14 Helvetica font (no font embedding, no images), so it is a few hundred
// lines and has no build or runtime cost.
//
// It consumes the SAME `Receipt` struct the ESC/POS formatter consumes, and uses
// the same `money()` / `tax_breakdown()` helpers, so the two renderers cannot
// compute a number independently. It never modifies the ESC/POS bytes.

#include "ReceiptFormatter.h"

#include <cstdint>
#include <string>

namespace pos::hardware {

// A5 portrait (595 x 842 pt) fits the 32-column receipt layout at 9 pt without
// wrapping a line. Chosen over a 80mm-roll page because the PDF is read on a
// screen or printed on A5/A4, not fed through the till printer.
inline constexpr float kPdfPageWidthPt  = 595.0f;
inline constexpr float kPdfPageHeightPt = 842.0f;

// Returns the complete PDF file as a byte string. Never throws for a valid
// Receipt; a negative amount is rendered as-is (the receipt is a record).
std::string format_receipt_pdf(const Receipt& r);

} // namespace pos::hardware
