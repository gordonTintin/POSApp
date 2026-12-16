// Purchase Orders page.
//
// Stage 17b. Create (DRAFT), send (DRAFT -> SENT), receive (SENT -> RECEIVED,
// writing PO_RECEIVE movements at Main) and cancel (DRAFT/SENT -> CANCELLED).
// There is deliberately no location selector here: receiving is Main-only via
// App::main_location_id() (see the narrowed constraint in stage-17a.md).
// Receiving never creates a supplier bill or moves the supplier balance; bills
// are created by hand on the Supplier Bills page.
#include "ui/App.h"

#include <cstdio>
#include <string>
#include <vector>

#include "ui/ui_common.h"

namespace pos::ui {
namespace {

const char* status_color(ImVec4& out, const std::string& status) {
    out = status == "RECEIVED"    ? ui::tok::success
          : status == "CANCELLED" ? ui::tok::text_dim
          : status == "SENT"      ? ui::tok::info
                                  : ui::tok::warning;   // DRAFT
    return status.c_str();
}

} // namespace

void draw_purchase_orders_page(App& app) {
    using namespace ui;

    if (app.po_dirty_) app.refresh_purchase_orders();

    const bool manager = app.is_manager();

    section_heading("Purchase orders");
    if (ImGui::Button("Refresh##po")) app.po_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");

    if (app.po_error_) {
        error_state(app.po_message_.c_str());
        return;
    }

    // ---- List ------------------------------------------------------------
    if (app.po_rows_.empty()) {
        empty_state("No purchase orders yet", "Create a draft order to start.");
    } else if (ImGui::BeginTable("##po_list", 6, kSmartTableFlags, smart_table_height(static_cast<int>(app.po_rows_.size()), false, 360.0f))) {
        ImGui::TableSetupColumn("Reference", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Supplier", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Units", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Created", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableHeadersRow();
        char total_buf[32];
        for (const auto& po : app.po_rows_) {
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(po.id));
            ImGui::TableNextColumn();
            if (ImGui::Selectable(po.reference.c_str(), app.po_selected_id_ == po.id,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowOverlap)) {
                app.select_purchase_order(po.id);
            }
            ImGui::TableNextColumn(); ImGui::TextUnformatted(po.supplier_name.c_str());
            ImGui::TableNextColumn();
            {
                ImVec4 c;
                state_badge(status_color(c, po.status), c);
            }
            ImGui::TableNextColumn(); right_text(std::to_string(po.units).c_str());
            ImGui::TableNextColumn(); right_text(money_buf(total_buf, po.total_cents));
            ImGui::TableNextColumn(); ImGui::TextUnformatted(po.created_at.c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- Selected order actions ------------------------------------------
    section_heading("Selected order");
    pos::db::PurchaseOrder selected;
    bool found = false;
    if (app.po_selected_id_ > 0) {
        const auto loaded = app.purchase_orders_repo_.find_by_id(app.po_selected_id_);
        if (loaded) { selected = *loaded; found = true; }
    }

    if (!found) {
        empty_state("No order selected", "Pick an order above.");
    } else {
        ImGui::Text("%s · %s · status %s", selected.reference.c_str(),
                    selected.supplier_name.c_str(), selected.status.c_str());
        if (!selected.lines.empty() && ImGui::BeginTable("##po_lines", 5, kTableFlags)) {
            ImGui::TableSetupColumn("SKU", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Ordered", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableSetupColumn("Received", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableSetupColumn("Line total", ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableHeadersRow();
            char buf[32];
            for (const auto& l : selected.lines) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(l.sku.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(l.name.c_str());
                ImGui::TableNextColumn(); right_text(std::to_string(l.quantity).c_str());
                ImGui::TableNextColumn(); right_text(std::to_string(l.received_units).c_str());
                ImGui::TableNextColumn(); right_text(money_buf(buf, l.line_total_cents));
            }
            ImGui::EndTable();
        }

        ImGui::BeginDisabled(!manager || selected.status != "DRAFT");
        if (ImGui::Button("Send order")) app.send_purchase_order();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!manager || selected.status != "SENT");
        if (ImGui::Button("Receive at Main"))
            app.confirm_receive_po_.open(
                "Receive " + selected.reference + " at Main?",
                "Stock is added at Main and the order becomes RECEIVED. No supplier bill "
                "is created and the supplier balance does not move.",
                "Receive");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!manager ||
                             (selected.status != "DRAFT" && selected.status != "SENT"));
        if (ImGui::Button("Cancel order"))
            app.confirm_cancel_po_.open(
                "Cancel " + selected.reference + "?",
                "A cancelled order can never be received.", "Cancel order");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {}
    }

    // ---- Create a draft --------------------------------------------------
    section_heading("New draft order");
    ImGui::BeginDisabled(!manager);
    std::vector<std::string> sup_names{"Choose supplier…"};
    for (const auto& s : app.suppliers_)
        if (s.is_active) sup_names.push_back(s.name);
    std::vector<const char*> sup_ptrs;
    for (const auto& n : sup_names) sup_ptrs.push_back(n.c_str());
    if (app.po_supplier_index_ >= static_cast<int>(sup_ptrs.size())) app.po_supplier_index_ = 0;
    std::vector<std::string> prod_names{"Choose product…"};
    for (const auto& r : app.stock_rows_) prod_names.push_back(r.product.sku + "  " + r.product.name);
    std::vector<const char*> prod_ptrs;
    for (const auto& n : prod_names) prod_ptrs.push_back(n.c_str());
    if (app.po_product_index_ >= static_cast<int>(prod_ptrs.size())) app.po_product_index_ = 0;

    ImGui::SetNextItemWidth(220.0f);
    ImGui::Combo("Supplier##po", &app.po_supplier_index_, sup_ptrs.data(),
                 static_cast<int>(sup_ptrs.size()));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(300.0f);
    ImGui::Combo("Product##po", &app.po_product_index_, prod_ptrs.data(),
                 static_cast<int>(prod_ptrs.size()));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    ImGui::InputText("Qty##po", app.po_qty_, sizeof app.po_qty_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    ImGui::InputTextWithHint("Unit cost", "cents", app.po_cost_, sizeof app.po_cost_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    ImGui::InputTextWithHint("Reference", "optional", app.po_reference_, sizeof app.po_reference_);
    ImGui::SameLine();
    if (ImGui::Button("Create draft")) app.create_purchase_order();
    ImGui::EndDisabled();

    if (!app.po_message_.empty() && !app.po_error_) {
        ImGui::Spacing();
        msg_line(app.po_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
