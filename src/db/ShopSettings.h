#pragma once

// The seeded shop settings, read through one accessor each.
//
// app_settings has eleven seeded keys; the five functional ones (shop name,
// receipt header/footer, currency label, receipt path, low-stock threshold) are
// consumed here and nowhere else. Call sites depend on this header, never on
// SettingsRepository::get_text/get_int directly, so a key is parsed in exactly
// one place. `grep -rn 'get_text("' src` must only match SettingsRepository.cpp.
//
// These settings are display and defaulting only: they never change how money
// is stored (still int64 minor units) and never require a schema change.

#include "db/DatabaseManager.h"
#include "db/SettingsRepository.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pos::settings {

// Fallbacks are the values the application shipped with before the settings
// existed, so an unset (or missing) key behaves exactly as before.
inline constexpr const char* kDefaultShopName      = "Electrical Store";
inline constexpr const char* kDefaultCurrencyLabel = "$";
inline constexpr const char* kDefaultReceiptPath   = "receipts";
inline constexpr std::int64_t kDefaultLowStockThreshold = 10;

// One reader over a SettingsRepository, so every call site goes through the
// same parse and the same defaults.
class ShopSettings {
public:
    explicit ShopSettings(pos::db::SettingsRepository& repo) : repo_(repo) {}

    std::string shop_name();            // receipt header line + About page
    std::vector<std::string> receipt_header_lines();   // "" -> no header
    std::vector<std::string> receipt_footer_lines();   // "" -> no footer
    std::string currency_label();       // display only
    std::string receipt_path();         // printer file fallback directory
    std::int64_t low_stock_threshold(); // global default threshold
    std::string printer_path();         // Windows printer queue or port ("" = unset)
    std::string csv_export_path();      // default directory for CSV exports ("" = unset)
    // Stage 20: the shop's business-day timezone (IANA name). "" = machine local.
    // The single read path for the setting; every day boundary goes through
    // pos::core::business_date_of/today_business_date with this value.
    std::string business_timezone();
    // Stage 20 Phase 3a: directory for a PDF copy of the receipt. "" = no PDF.
    // The shop's default remains the ESC/POS path; the PDF is opt-in.
    std::string receipt_pdf_path();
    // Stage 26.5a: shop identity printed on the receipt header when set.
    // "" = not printed. Display-only; never affects how money is stored.
    std::string shop_address();
    std::string shop_phone();
    std::string vat_number();
    std::string business_pin();

    // Splits on '\n' and trims each line; blank lines are dropped (an empty
    // header means no header, not a blank line).
    static std::vector<std::string> split_lines(const std::string& raw);

private:
    pos::db::SettingsRepository& repo_;
};

} // namespace pos::settings
