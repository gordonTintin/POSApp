// Settings page (manager-only): typed editors over SettingsRepository.
//
// Each known key keeps a working text buffer (App::settings_bufs_) so a
// partially typed value is never written until Save is pressed. Numeric keys
// are validated by SettingsRepository::set_int (tax bps 0..10000, thresholds
// >= 0); the page only forwards.
#include "ui/App.h"

#include <cstdio>
#include <string>

#include "db/Migration.h"
#include "ui/ui_common.h"

namespace pos::ui {

void draw_settings_page(App& app) {
    using namespace ui;

    if (app.settings_dirty_) app.refresh_settings();

    section_heading("Shop settings");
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

    if (!app.settings_rows_.empty() && app.settings_bufs_) {
        // Stage 24-4: the settings table scrolls inside itself, reserving room
        // for the Database section + footer below it.
        if (ImGui::BeginTable("##settings", 3, kSmartTableFlags,
                              smart_table_height(static_cast<int>(app.settings_rows_.size()),
                                                 false, 190.0f))) {
            ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 200.0f);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableHeadersRow();

            for (std::size_t i = 0; i < app.settings_rows_.size(); ++i) {
                auto& row = app.settings_rows_[i];
                ImGui::TableNextRow();
                ImGui::PushID(static_cast<int>(i));

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.key.c_str());
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputText("##setting_value", app.settings_bufs_[i],
                                 sizeof(app.settings_bufs_[i]));
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Save")) app.save_setting(i);

                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    // ---- Database information --------------------------------------------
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
