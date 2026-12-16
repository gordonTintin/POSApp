// Activity log page (manager-only): browse audit_logs written by every repo.
//
// Filters by date range, username and action type through
// AuditLogRepository::list(). Read-only: this page never writes.
#include "ui/App.h"

#include <string>
#include <vector>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_activity_log_page(App& app) {
    using namespace ui;

    if (app.audit_dirty_) app.refresh_activity_log();

    section_heading("Activity log");
    ImGui::SetNextItemWidth(140.0f);
    if (ImGui::InputText("##audit_from", app.audit_from_, sizeof app.audit_from_,
                         ImGuiInputTextFlags_EnterReturnsTrue))
        app.audit_dirty_ = true;
    ImGui::SameLine();
    ImGui::TextUnformatted("to");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f);
    if (ImGui::InputText("##audit_to", app.audit_to_, sizeof app.audit_to_,
                         ImGuiInputTextFlags_EnterReturnsTrue))
        app.audit_dirty_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Refresh##audit")) app.audit_dirty_ = true;

    // Username + action type combos (slot 0 = any).
    std::vector<std::string> user_names{"Any user"};
    user_names.insert(user_names.end(), app.audit_users_.begin(), app.audit_users_.end());
    std::vector<const char*> user_ptrs;
    for (const auto& n : user_names) user_ptrs.push_back(n.c_str());
    std::vector<std::string> action_names{"Any action"};
    action_names.insert(action_names.end(), app.audit_actions_.begin(), app.audit_actions_.end());
    std::vector<const char*> action_ptrs;
    for (const auto& n : action_names) action_ptrs.push_back(n.c_str());

    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::Combo("User##audit", &app.audit_user_index_, user_ptrs.data(),
                     static_cast<int>(user_ptrs.size())))
        app.audit_dirty_ = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(240.0f);
    if (ImGui::Combo("Action##audit", &app.audit_action_index_, action_ptrs.data(),
                     static_cast<int>(action_ptrs.size())))
        app.audit_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");

    if (app.audit_error_) {
        error_state(app.audit_message_.c_str());
        return;
    }

    if (app.audit_rows_.empty()) {
        empty_state("No audit entries for this filter");
    } else if (ImGui::BeginTable("##audit", 5, kSmartTableFlags, smart_table_height(static_cast<int>(app.audit_rows_.size()), false, 80.0f))) {
        ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableSetupColumn("User", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 230.0f);
        ImGui::TableSetupColumn("Entity", ImGuiTableColumnFlags_WidthFixed, 160.0f);
        ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& r : app.audit_rows_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.created_at.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.username.empty() ? "—" : r.username.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.action_type.c_str());
            ImGui::TableNextColumn();
            if (r.entity_id > 0)
                ImGui::Text("%s #%lld", r.entity_type.c_str(), static_cast<long long>(r.entity_id));
            else
                ImGui::TextUnformatted(r.entity_type.c_str());
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted(r.details_json.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
