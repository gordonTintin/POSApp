// Categories page: the catalog's category buckets.
//
// A dedicated surface (Stage 8): create/edit through the shared modal in
// catalog_forms.cpp, activate/deactivate toggles wired to
// CategoryRepository::set_active, product counts, and the four shared states.
// All writes stay in App actions / repositories.
#include "ui/App.h"

#include <cstdio>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_categories_page(App& app) {
    using namespace ui;
    BeginPageBody("##page_body");
    using namespace ui;

    if (app.lookup_dirty_) app.refresh_catalog_lookups();

    const bool manager = app.is_manager();

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Categories");
    if (ImGui::Button("Refresh##cat")) {
        app.lookup_dirty_ = true;
        app.stock_dirty_ = true;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Show inactive##cat", &app.cat_show_inactive_);
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();

    ImGui::BeginDisabled(!manager);
    if (ImGui::Button("New category")) app.open_create_category();
    ImGui::EndDisabled();
    if (!manager) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Manager role required to add or edit categories.");
        ImGui::PopStyleColor();
    }

    // ---- Table -----------------------------------------------------------
    int shown = 0;
    for (const auto& c : app.categories_)
        if (app.cat_show_inactive_ || c.is_active) ++shown;

    if (shown == 0) {
        empty_state("No categories match the filters",
                    "Create a category to group electrical products.");
    } else if (ImGui::BeginTable("##categories_table", 5, kTableFlags)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Products", ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableHeadersRow();

        for (const auto& c : app.categories_) {
            if (!app.cat_show_inactive_ && !c.is_active) continue;
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(c.id));

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(c.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(c.description.empty() ? "—" : c.description.c_str());
            ImGui::TableNextColumn();
            right_text(std::to_string(c.product_count).c_str());
            ImGui::TableNextColumn();
            if (c.is_active) state_badge("ACTIVE", tok::success);
            else             state_badge("INACTIVE", tok::text_dim);

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!manager);
            if (ImGui::SmallButton("Edit")) app.open_edit_category(c.id);
            ImGui::SameLine();
            if (ImGui::SmallButton(c.is_active ? "Deactivate" : "Activate")) {
                if (c.is_active)
                    app.request_deactivate(App::DeactivateTarget::Category, c.id, c.name);
                else
                    app.set_category_active(c.id, true);
            }
            ImGui::EndDisabled();

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    if (!app.catalog_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.catalog_message_, app.catalog_error_);
    }

    // ---- Footer ----------------------------------------------------------
    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
    EndPageBody();
}

} // namespace pos::ui
