// Settings page (manager-only): typed editors over SettingsRepository.
//
// Each known key keeps a working text buffer (App::settings_bufs_) so a
// partially typed value is never written until Save is pressed. Numeric keys
// are validated by SettingsRepository::set_int (tax bps 0..10000, thresholds
// >= 0); the page only forwards.
//
// Stage 26.1: the rows are grouped by concern (Shop / Receipt / Business day)
// instead of an alphabetical dump of every app_settings row.
//   * currency_label is surfaced as the labeled "Currency label" field (the
//     single read path is ShopSettings::currency_label() — the page does not
//     add a second parse), with a live preview of the effective label.
//   * default_tax_bps is a dead setting until the 26.5 tax arc (ui-plan.md
//     26.1 TODO) — it is hidden from the settings list (still seeded in the
//     database; wiring it is the tax arc's job). schema_version stays shown
//     read-only in the Database section, as before.
//   * The groups render as ONE table (section rows + data rows) so the page
//     keeps the Stage 24/25 invariant: the page itself never scrolls; a table
//     that exceeds the viewport scrolls inside itself.
//
// The row helpers below are lambdas inside draw_settings_page on purpose:
// they reach into App's private settings rows/buffers, and only the friend
// page function (and its inlined lambdas) may do that.
#include "ui/App.h"

#include <cstdio>
#include <string>
#include <vector>

#include "db/Migration.h"
#include "ui/ui_common.h"

namespace pos::ui {

namespace {

// One row of the grouped settings table. `key` is the app_settings key;
// `name` is the friendly label; `buf` points at the per-key working buffer
// (App::settings_bufs_, filled by refresh_settings() for every stored row);
// `section` rows render a dim group title (no value, no Save).
struct SettingRow {
    const char* key;
    const char* name;
    char* buf;
    int buf_size;
    bool section;
};

} // namespace

void draw_settings_page(App& app) {
    using namespace ui;

    if (app.settings_dirty_) app.refresh_settings();

    section_heading("Settings");
    if (ImGui::Button("Refresh##settings")) app.settings_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();
    // Sends a known test page through the real print path (printer_path is
    // normally unset, so this reports "no printer configured" and falls back).
    if (ImGui::Button("Test printer##settings")) app.run_printer_test();
    if (!app.printer_test_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.printer_test_message_, app.printer_test_error_);
    }

    if (app.settings_error_) {
        error_state(app.settings_message_.c_str());
        return;
    }

    if (app.settings_bufs_) {
        // Matches the per-row buffer size declared next to settings_bufs_
        // (App.h: char[256]); sizeof is not expressible on the unique_ptr
        // member, so the size is pinned here.
        constexpr int kBufSize = 256;

        // The per-key working buffer for a stored row (nullptr if absent).
        const auto buf_of = [&](const char* key) -> char* {
            for (std::size_t i = 0; i < app.settings_rows_.size(); ++i)
                if (app.settings_rows_[i].key == key) return app.settings_bufs_[i];
            return nullptr;
        };
        const auto add_row = [&](std::vector<SettingRow>& out, const char* key,
                                 const char* name, char* buf) {
            out.push_back(SettingRow{key, name, buf, kBufSize, false});
        };
        const auto add_section = [&](std::vector<SettingRow>& out, const char* title) {
            out.push_back(SettingRow{title, title, nullptr, 0, true});
        };

        std::vector<SettingRow> rows;
        // ---- Shop ------------------------------------------------------------
        // The currency label is the labeled field the money displays use
        // (receipts, product labels, the printer test page read it through
        // ShopSettings::currency_label() — this page only edits the stored row).
        add_section(rows, "Shop");
        if (char* b = buf_of("shop_name"))       add_row(rows, "shop_name", "Shop name", b);
        if (char* b = buf_of("shop_address"))    add_row(rows, "shop_address", "Shop address", b);
        if (char* b = buf_of("shop_phone"))      add_row(rows, "shop_phone", "Shop phone", b);
        if (char* b = buf_of("currency_label"))  add_row(rows, "currency_label", "Currency label", b);
        if (char* b = buf_of("vat_number"))      add_row(rows, "vat_number", "VAT number", b);
        if (char* b = buf_of("business_pin"))    add_row(rows, "business_pin", "Business PIN", b);
        // ---- Receipt ---------------------------------------------------------
        add_section(rows, "Receipt");
        for (const char* k : {"receipt_header", "receipt_footer",
                              "receipt_path", "receipt_pdf_path", "printer_path"})
            if (char* b = buf_of(k))
                add_row(rows, k, k, b);
        // ---- Business day ----------------------------------------------------
        add_section(rows, "Business day");
        if (char* b = buf_of("business_timezone"))
            add_row(rows, "business_timezone", "Business day timezone", b);
        // ---- Inventory -------------------------------------------------------
        add_section(rows, "Inventory");
        if (char* b = buf_of("low_stock_threshold"))
            add_row(rows, "low_stock_threshold", "Low stock threshold", b);
        // ---- Exports ---------------------------------------------------------
        add_section(rows, "Exports");
        if (char* b = buf_of("csv_export_path"))
            add_row(rows, "csv_export_path", "CSV export path", b);

        // One table for all groups: the section rows keep the page from adding
        // per-table chrome, so at 720p the table scrolls inside itself and the
        // page itself never scrolls (Stage 24/25 invariant).
        if (rows.size() > 3) {  // section rows + at least one data row
            if (ImGui::BeginTable("##settings_rows", 3, kSmartTableFlags,
                                  smart_table_height(static_cast<int>(rows.size()), false, 190.0f))) {
                ImGui::TableSetupColumn("Setting", ImGuiTableColumnFlags_WidthFixed, 200.0f);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80.0f);
                ImGui::TableHeadersRow();
                for (const SettingRow& r : rows) {
                    ImGui::TableNextRow();
                    if (r.section) {
                        ImGui::TableSetColumnIndex(0);
                        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                        ImGui::TextUnformatted(r.name);
                        ImGui::PopStyleColor();
                        continue;
                    }
                    ImGui::PushID(r.key);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(r.name);
                    ImGui::TableNextColumn();
                    if (r.buf) {
                        ImGui::SetNextItemWidth(-1.0f);
                        ImGui::InputText("##setting_value", r.buf, r.buf_size);
                    }
                    ImGui::TableNextColumn();
                    // save_setting takes the settings_rows_ index; look it up by key.
                    for (std::size_t i = 0; i < app.settings_rows_.size(); ++i)
                        if (app.settings_rows_[i].key == r.key) {
                            if (ImGui::SmallButton("Save"))
                                app.save_setting(static_cast<int>(i));
                            break;
                        }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }

        // The effective currency label, live, from the stored row itself.
        if (char* b = buf_of("currency_label")) {
            char preview[32];
            pos::core::format_money_into(preview, sizeof preview, 1234, b[0] ? b : "$");
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::Text("Currency label is shown on every money value, e.g. %s (currently %s).",
                        preview, b[0] ? b : "(empty)");
            ImGui::PopStyleColor();
        }
    }

    // ---- Database + schema version -----------------------------------------
    // schema_version is migration-internal: shown read-only, never editable.
    // default_tax_bps is deliberately NOT listed here: it is a dead setting
    // until the 26.5 tax arc (ui-plan.md 26.1 TODO) and must not look wired.
    section_heading("Database");
    ImGui::Text("Path: %s", app.db_.path().c_str());
    ImGui::Text("Schema version: %d", pos::db::Migrator::target_version());

    if (!app.settings_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.settings_message_, app.settings_error_);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
