#include "db/ShopSettings.h"

#include <string>
#include <vector>

namespace pos::settings {
namespace {

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

} // namespace

std::vector<std::string> ShopSettings::split_lines(const std::string& raw) {
    std::vector<std::string> lines;
    std::string current;
    for (char c : raw) {
        if (c == '\n') {
            const std::string line = trim(current);
            if (!line.empty()) lines.push_back(line);
            current.clear();
        } else if (c != '\r') {
            current.push_back(c);
        }
    }
    const std::string line = trim(current);
    if (!line.empty()) lines.push_back(line);
    return lines;
}

std::string ShopSettings::shop_name() {
    const std::string value = trim(repo_.get_text("shop_name", kDefaultShopName));
    return value.empty() ? std::string(kDefaultShopName) : value;
}

std::vector<std::string> ShopSettings::receipt_header_lines() {
    return split_lines(repo_.get_text("receipt_header", ""));
}

std::vector<std::string> ShopSettings::receipt_footer_lines() {
    return split_lines(repo_.get_text("receipt_footer", ""));
}

std::string ShopSettings::currency_label() {
    const std::string value = repo_.get_text("currency_label", kDefaultCurrencyLabel);
    return value.empty() ? std::string(kDefaultCurrencyLabel) : value;
}

std::string ShopSettings::receipt_path() {
    const std::string value = trim(repo_.get_text("receipt_path", ""));
    return value.empty() ? std::string(kDefaultReceiptPath) : value;
}

std::int64_t ShopSettings::low_stock_threshold() {
    const std::int64_t value = repo_.get_int("low_stock_threshold", kDefaultLowStockThreshold);
    return value < 0 ? kDefaultLowStockThreshold : value;
}

std::string ShopSettings::printer_path() {
    return trim(repo_.get_text("printer_path", ""));
}

std::string ShopSettings::csv_export_path() {
    return trim(repo_.get_text("csv_export_path", ""));
}

std::string ShopSettings::business_timezone() {
    return trim(repo_.get_text("business_timezone", ""));
}

std::string ShopSettings::receipt_pdf_path() {
    return trim(repo_.get_text("receipt_pdf_path", ""));
}

std::string ShopSettings::shop_address() {
    return trim(repo_.get_text("shop_address", ""));
}

std::string ShopSettings::shop_phone() {
    return trim(repo_.get_text("shop_phone", ""));
}

std::string ShopSettings::vat_number() {
    return trim(repo_.get_text("vat_number", ""));
}

std::string ShopSettings::business_pin() {
    return trim(repo_.get_text("business_pin", ""));
}

} // namespace pos::settings
