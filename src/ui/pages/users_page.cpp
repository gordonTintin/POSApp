// User management page (manager-only): list, create, rename/role, reset PIN,
// activate/deactivate. The repository enforces the Manager role and the
// "never leave zero active managers" rule; this page only mirrors it.
#include "ui/App.h"

#include <string>

#include "db/UserRepository.h"   // kRoles
#include "ui/ui_common.h"

namespace pos::ui {

void draw_users_page(App& app) {
    using namespace ui;

    if (app.users_dirty_) app.refresh_users();

    const bool selected_exists =
        app.selected_user_id_ != 0 &&
        static_cast<std::size_t>(app.selected_user_id_) <= app.user_rows_.size();
    pos::db::User selected;
    if (selected_exists) {
        for (const auto& u : app.user_rows_)
            if (u.id == app.selected_user_id_) { selected = u; break; }
    }

    // ---- Toolbar ---------------------------------------------------------
    section_heading("User management");
    if (ImGui::Button("Refresh##users")) app.users_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing\u2026");

    if (app.users_error_) {
        error_state(app.users_message_.c_str());
        return;
    }

    // ---- Table -----------------------------------------------------------
    if (app.user_rows_.empty()) {
        empty_state("No users");
    } else if (ImGui::BeginTable("##users", 6, kSmartTableFlags, smart_table_height(static_cast<int>(app.user_rows_.size()), false, 230.0f))) {
        ImGui::TableSetupColumn("Username", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Role", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableSetupColumn("Last sign-in", ImGuiTableColumnFlags_WidthFixed, 160.0f);
        ImGui::TableSetupColumn("Created", ImGuiTableColumnFlags_WidthFixed, 160.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableHeadersRow();
        for (const auto& u : app.user_rows_) {
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(u.id));
            ImGui::TableNextColumn();
            if (ImGui::Selectable(u.username.c_str(), app.selected_user_id_ == u.id,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowOverlap)) {
                app.select_user(u.id);
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(u.role.c_str());
            ImGui::TableNextColumn();
            if (u.is_active) state_badge("ACTIVE", tok::success);
            else             state_badge("INACTIVE", tok::text_dim);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(u.last_login_at.empty() ? "\u2014" : u.last_login_at.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(u.created_at.empty() ? "\u2014" : u.created_at.c_str());
            ImGui::TableNextColumn();
            if (ImGui::SmallButton(u.is_active ? "Deactivate" : "Activate")) {
                if (u.is_active)
                    app.request_deactivate(App::DeactivateTarget::User, u.id, u.username);
                else
                    app.set_user_active(u.id, true);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- Create user -----------------------------------------------------
    section_heading("Add user");
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("Username##new", "3-32 chars", app.new_user_name_,
                             sizeof app.new_user_name_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180.0f);
    ImGui::InputTextWithHint("PIN##new", "4+ chars with a digit", app.new_user_pin_,
                             sizeof app.new_user_pin_,
                             ImGuiInputTextFlags_Password);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f);
    ImGui::Combo("Role##new", &app.new_user_role_index_, pos::db::kRoles,
                 IM_ARRAYSIZE(pos::db::kRoles));
    ImGui::SameLine();
    if (ImGui::Button("Create user")) app.create_user();

    // ---- Edit selected ---------------------------------------------------
    section_heading("Selected user");
    if (!selected_exists) {
        empty_state("No user selected", "Pick a user in the table to edit or reset.");
    } else {
        ImGui::Text("Editing %s", selected.username.c_str());
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputText("Username##edit", app.user_name_buf_, sizeof app.user_name_buf_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        ImGui::Combo("Role##edit", &app.user_role_index_, pos::db::kRoles,
                     IM_ARRAYSIZE(pos::db::kRoles));
        ImGui::SameLine();
        if (ImGui::Button("Save changes")) app.save_user();

        ImGui::Spacing();
        ImGui::SetNextItemWidth(180.0f);
        ImGui::InputTextWithHint("New PIN##reset", "reset PIN", app.new_user_pin_,
                                 sizeof app.new_user_pin_,
                                 ImGuiInputTextFlags_Password);
        ImGui::SameLine();
        if (ImGui::Button("Reset PIN")) app.reset_user_pin();
    }

    if (!app.users_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.users_message_, app.users_error_);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
