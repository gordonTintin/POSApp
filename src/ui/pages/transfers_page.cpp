// Transfers page: move stock between locations.
//
// Stage 17a-4. The Transfers page is the one place in this arc with location
// combos (see the narrowed constraint in stage-17a.md): a transfer without a
// source and destination is meaningless. Sale and PO receive stay Main-only.
// Writing stays in App::submit_transfer() -> TransferRepository::create_transfer,
// which rejects from == to, unknown/inactive locations and over-transfers.
#include "ui/App.h"

#include <cstdio>
#include <string>
#include <vector>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_transfers_page(App& app) {
    using namespace ui;

    if (app.transfers_dirty_) app.refresh_transfers();

    const bool manager = app.is_manager();

    section_heading("Stock transfers");
    if (ImGui::Button("Refresh##trf")) app.transfers_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");

    if (app.transfers_error_) {
        error_state(app.transfers_message_.c_str());
        return;
    }

    if (!manager) {
        perm_denied("Recording a transfer requires the Manager role.");
    } else {
        // from / to combos (both from active locations) — the sole location
        // selectors in this arc.
        std::vector<std::string> loc_names{"—"};
        for (const auto& l : app.transfer_locations_) loc_names.push_back(l.name);
        std::vector<const char*> loc_ptrs;
        for (const auto& n : loc_names) loc_ptrs.push_back(n.c_str());
        if (app.transfer_from_index_ >= static_cast<int>(loc_ptrs.size()))
            app.transfer_from_index_ = 0;
        if (app.transfer_to_index_ >= static_cast<int>(loc_ptrs.size()))
            app.transfer_to_index_ = 0;

        ImGui::SetNextItemWidth(180.0f);
        ImGui::Combo("From##trf", &app.transfer_from_index_, loc_ptrs.data(),
                     static_cast<int>(loc_ptrs.size()));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(180.0f);
        ImGui::Combo("To##trf", &app.transfer_to_index_, loc_ptrs.data(),
                     static_cast<int>(loc_ptrs.size()));

        // Product + quantity.
        std::vector<std::string> prod_names{"Choose product…"};
        for (const auto& row : app.stock_rows_)
            prod_names.push_back(row.product.sku + "  " + row.product.name);
        std::vector<const char*> prod_ptrs;
        for (const auto& n : prod_names) prod_ptrs.push_back(n.c_str());
        if (app.transfer_product_index_ >= static_cast<int>(prod_ptrs.size()))
            app.transfer_product_index_ = 0;
        ImGui::SetNextItemWidth(320.0f);
        ImGui::Combo("Product##trf", &app.transfer_product_index_, prod_ptrs.data(),
                     static_cast<int>(prod_ptrs.size()));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::InputText("Qty##trf", app.transfer_qty_, sizeof app.transfer_qty_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(180.0f);
        ImGui::InputTextWithHint("Reference##trf", "optional", app.transfer_reference_,
                                 sizeof app.transfer_reference_);
        ImGui::SameLine();
        const bool same_location = app.transfer_from_index_ > 0 &&
                                   app.transfer_from_index_ == app.transfer_to_index_;
        ImGui::BeginDisabled(app.transfer_from_index_ <= 0 || app.transfer_to_index_ <= 0 ||
                             same_location || app.transfer_product_index_ <= 0);
        if (ImGui::Button("Record transfer")) app.submit_transfer();
        ImGui::EndDisabled();
        if (same_location) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::error);
            ImGui::TextUnformatted("Source and destination must differ.");
            ImGui::PopStyleColor();
        }
    }

    // ---- History -----------------------------------------------------------
    section_heading("Recent transfers");
    if (app.transfer_rows_.empty()) {
        empty_state("No transfers yet",
                    "A transfer moves whole units from one location to another; it never "
                    "changes total inventory value.");
    } else if (ImGui::BeginTable("##transfers", 6, kSmartTableFlags, smart_table_height(static_cast<int>(app.transfer_rows_.size()), false, 80.0f))) {
        ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableSetupColumn("From", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("To", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Units", ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableSetupColumn("By", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Reference", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& t : app.transfer_rows_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(t.created_at.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(t.from_name.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(t.to_name.c_str());
            ImGui::TableNextColumn(); right_text(std::to_string(t.units).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(t.username.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(t.reference.c_str());
        }
        ImGui::EndTable();
    }

    if (!app.transfers_message_.empty() && !app.transfers_error_) {
        ImGui::Spacing();
        msg_line(app.transfers_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
