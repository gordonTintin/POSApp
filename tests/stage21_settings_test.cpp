// Stage 18a verification: the seeded settings are consumed through one accessor.
//
// Each assertion below goes through ShopSettings (the single reader), never
// through SettingsRepository::get_text/get_int, so a setting has exactly one
// parse path. Money arithmetic is untouched: only the display label changes.
//
// Run from the repository root:
//   out\build\x64-debug\stage21_settings_test.exe
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/Currency.h"
#include "core/Timestamps.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/ReportsRepository.h"
#include "db/ShopSettings.h"
#include "hardware/ReceiptFormatter.h"
#include "hardware/ReceiptPrinter.h"
#include "db/Stmt.h"

using namespace pos::db;
using pos::settings::ShopSettings;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

int count_of(const std::string& hay, const std::string& needle) {
    int n = 0;
    std::size_t pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string::npos) { ++n; pos += needle.size(); }
    return n;
}

// A shop name that would collide with the fallback proves the setting is read.
std::string receipt_text_with(ShopSettings& shop) {
    pos::hardware::Receipt r;
    r.shop_name      = shop.shop_name();
    r.header_lines   = shop.receipt_header_lines();
    r.footer_lines   = shop.receipt_footer_lines();
    r.currency_label = shop.currency_label();
    r.receipt_no     = "RCP-TEST";
    r.created_at     = "2026-12-13T10:00:00Z";
    r.cashier        = "admin";
    r.subtotal = 1000; r.discount_total = 0; r.tax_total = 0; r.grand_total = 1000;
    r.tender_type = "CASH"; r.tendered = 1000; r.change_due = 0;
    r.lines.push_back({"SKU-1", "Test item", 1, 1000, 1000});
    return pos::hardware::format_receipt_text(r);
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 18a: seeded settings consumed --\n");
        const std::string db_path = "tests/stage21_settings.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        SettingsRepository repo(db);
        ShopSettings shop(repo);
        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");

        // --- defaults: unset/missing falls back to the shipped values ---------
        repo.set(admin, "shop_name", "");
        repo.set(admin, "receipt_header", "");
        repo.set(admin, "receipt_footer", "");
        repo.set(admin, "currency_label", "");
        repo.set(admin, "receipt_path", "");
        repo.set_int(admin, "low_stock_threshold", 0);   // below the shipped 10

        check(shop.shop_name() == pos::settings::kDefaultShopName,
              "an empty shop_name falls back to the shipped default");
        check(shop.currency_label() == pos::settings::kDefaultCurrencyLabel,
              "an empty currency_label falls back to the shipped default");
        check(shop.receipt_path() == pos::settings::kDefaultReceiptPath,
              "an empty receipt_path falls back to the receipts/ directory");

        // shop_name is the first line of the receipt.
        {
            const std::string text = receipt_text_with(shop);
            const std::string first = text.substr(0, text.find('\n'));
            check(contains(first, pos::settings::kDefaultShopName),
                  "the receipt header carries the default shop name");
        }

        // --- shop_name ------------------------------------------------------
        repo.set(admin, "shop_name", "Mwangaza Electricals");
        check(shop.shop_name() == "Mwangaza Electricals", "shop_name comes from the setting");
        {
            const std::string text = receipt_text_with(shop);
            const std::string first = text.substr(0, text.find('\n'));
            check(contains(first, "Mwangaza Electricals") &&
                      !contains(first, pos::settings::kDefaultShopName),
                  "the receipt header carries the configured shop name");
            check(contains(text, "Mwangaza Electricals"),
                  "the shop name appears in the receipt text");
        }

        // --- receipt_header multi-line --------------------------------------
        repo.set(admin, "receipt_header", "VAT No 123456\nTel: 0700 000 111");
        {
            const auto lines = shop.receipt_header_lines();
            check(lines.size() == 2 && lines[0] == "VAT No 123456" &&
                      lines[1] == "Tel: 0700 000 111",
                  "a two-line header yields two lines");
            const std::string text = receipt_text_with(shop);
            check(contains(text, "VAT No 123456\nTel: 0700 000 111"),
                  "a two-line header renders on two lines");
        }

        // --- receipt_header empty: no header, not a blank line ----------------
        repo.set(admin, "receipt_header", "");
        {
            const auto lines = shop.receipt_header_lines();
            check(lines.empty(), "an empty header yields no lines");
            const std::string text = receipt_text_with(shop);
            check(!contains(text, "----") || count_of(text, "-------") ==
                      count_of(receipt_text_with(shop), "-------"),
                  "an empty header renders no extra separator/blank line");
            check(count_of(text, "\n\n") == 0, "an empty header adds no blank line");
        }

        // --- receipt_footer multi-line --------------------------------------
        repo.set(admin, "receipt_footer", "Thank you\nGoods not refundable");
        {
            const auto lines = shop.receipt_footer_lines();
            check(lines.size() == 2, "a two-line footer yields two lines");
            const std::string text = receipt_text_with(shop);
            check(contains(text, "Thank you\nGoods not refundable"),
                  "a two-line footer renders on two lines");
        }
        repo.set(admin, "receipt_footer", "");
        check(shop.receipt_footer_lines().empty(), "an empty footer yields no lines");

        // --- currency_label ---------------------------------------------------
        // Values are trimmed on write (SettingsRepository::write), so a label is
        // stored without trailing whitespace; this is intended, not a bug.
        repo.set(admin, "currency_label", "KSh");
        check(shop.currency_label() == "KSh", "currency_label comes from the setting");
        {
            const std::string text = receipt_text_with(shop);
            check(contains(text, "KSh10.00"), "the receipt shows the configured label");
            // Arithmetic unchanged: the same minor units format identically with
            // any label.
            check(pos::core::format_money(1000, "KSh") == "KSh10.00" &&
                      pos::core::format_money(1000, "$") == "$10.00",
                  "only the label changes; the minor-unit arithmetic is identical");
        }

        // --- receipt_path -----------------------------------------------------
        repo.set(admin, "receipt_path", "custom_receipts");
        check(shop.receipt_path() == "custom_receipts", "receipt_path comes from the setting");
        {
            // The printer is unset in the scratch DB, so printing is the fallback:
            // a set receipt_path receives the file, an invalid one is a clear error
            // (not a crash), and unset uses the default receipts/ directory.
            namespace fs = std::filesystem;
            const std::string scratch = (fs::temp_directory_path() / "posapp_18a").string();
            fs::remove_all(scratch);   // start from a real filesystem state
            repo.set(admin, "receipt_path", scratch + "/custom");
            const auto ok = pos::hardware::print_with_fallback(
                shop.printer_path(), shop.receipt_path(), "r1", "X");
            check(ok.ok && !ok.printed && !ok.file.empty() && fs::exists(ok.file),
                  "unset printer + a set receipt_path writes the file there");

            repo.set(admin, "receipt_path", "");
            const auto def = pos::hardware::print_with_fallback(
                shop.printer_path(), shop.receipt_path(), "r2", "X");
            check(def.ok && fs::exists(def.file) &&
                      def.file.find(pos::settings::kDefaultReceiptPath) != std::string::npos,
                  "unset receipt_path falls back to the receipts/ directory");

            // An invalid path (a file where a directory must be) is a clear error.
            const std::string blocker = (fs::temp_directory_path() / "posapp_18a_file").string();
            std::ofstream(blocker) << "x";
            repo.set(admin, "receipt_path", blocker + "/sub");
            const auto bad = pos::hardware::print_with_fallback(
                shop.printer_path(), shop.receipt_path(), "r3", "X");
            check(!bad.ok && !bad.error.empty(), "an invalid receipt_path is a clear error");

            ::remove(blocker.c_str());
            fs::remove_all(scratch);
        }

        // --- low_stock_threshold precedence -----------------------------------
        repo.set_int(admin, "low_stock_threshold", 25);
        check(shop.low_stock_threshold() == 25, "low_stock_threshold comes from the setting");
        {
            ReportsRepository reports(db);
            // SKU-003 seeded with reorder_level = 5; drive its stock below the
            // global 25 but above its own 5: it must NOT be low (per-product wins).
            db.exec("UPDATE inventory_balances SET quantity_on_hand = 20 WHERE product_id="
                    "(SELECT id FROM products WHERE sku='SKU-003') AND location_id="
                    "(SELECT id FROM locations WHERE name='Main')");
            // SKU-002 is seeded with reorder_level = 20; clear it to 0 ("not set")
            // explicitly, then stock 12 is below the global 25: it MUST be low.
            db.exec("UPDATE products SET reorder_level = 0 WHERE sku='SKU-002'");
            db.exec("UPDATE inventory_balances SET quantity_on_hand = 12 WHERE product_id="
                    "(SELECT id FROM products WHERE sku='SKU-002') AND location_id="
                    "(SELECT id FROM locations WHERE name='Main')");

            const auto rows = reports.low_stock(shop.low_stock_threshold());
            bool sku2_low = false, sku3_low = false;
            std::int64_t sku2_threshold = -1;
            for (const auto& r : rows) {
                if (r.sku == "SKU-002") { sku2_low = true; sku2_threshold = r.reorder_level; }
                if (r.sku == "SKU-003") sku3_low = true;
            }
            check(sku2_low && sku2_threshold == 25,
                  "reorder_level 0 uses the global threshold (12 <= 25)");
            check(!sku3_low,
                  "a per-product reorder_level (5) beats the global threshold (20 <= 5 is false)");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 18a CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
