// Suppliers page: supplier directory, terms and current balance.
//
// A dedicated surface (Stage 8). Create/edit through the shared modal in
// catalog_forms.cpp; activate/deactivate toggles wired to
// SupplierRepository::set_active. balance_due_cents is read-only here — it is
// written only by PaymentRepository (supplier bill settlement).
#include "ui/App.h"

#include <cstdio>
#include <string>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_suppliers_page(App& app) {
    using namespace ui;

    if (app.lookup_dirty_) app.refresh_catalog_lookups();

    const bool manager = app.is_manager();

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Suppliers");
    if (ImGui::Button("Refresh##sup")) {
        app.lookup_dirty_ = true;
        app.stock_dirty_ = true;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Show inactive##sup", &app.sup_show_inactive_);
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();

    ImGui::BeginDisabled(!manager);
    if (ImGui::Button("New supplier")) app.open_create_supplier();
    ImGui::EndDisabled();
    if (!manager) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Manager role required to add or edit suppliers.");
        ImGui::PopStyleColor();
    }

    // ---- Table -----------------------------------------------------------
    int shown = 0;
    for (const auto& s : app.suppliers_)
        if (app.sup_show_inactive_ || s.is_active) ++shown;

    if (shown == 0) {
        empty_state("No suppliers match the filters",
                    "Create a supplier before recording supplier payments.");
    } else if (ImGui::BeginTable("##suppliers_table", 7, kTableFlags)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Contact", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Phone", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Terms", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableSetupColumn("Balance due", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableHeadersRow();

        char balance_buf[32];
        for (const auto& s : app.suppliers_) {
            if (!app.sup_show_inactive_ && !s.is_active) continue;
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(s.id));

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s.contact_person.empty() ? "—" : s.contact_person.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s.phone.empty() ? "—" : s.phone.c_str());
            ImGui::TableNextColumn();
            {
                char terms[24];
                std::snprintf(terms, sizeof terms, "%lld d",
                              static_cast<long long>(s.payment_terms_days));
                right_text(terms);
            }
            ImGui::TableNextColumn();
            right_text(money_buf(balance_buf, s.balance_due_cents));
            ImGui::TableNextColumn();
            if (s.is_active) state_badge("ACTIVE", tok::success);
            else             state_badge("INACTIVE", tok::text_dim);

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!manager);
            if (ImGui::SmallButton("Edit")) app.open_edit_supplier(s.id);
            ImGui::SameLine();
            if (ImGui::SmallButton(s.is_active ? "Deactivate" : "Activate")) {
                if (s.is_active)
                    app.request_deactivate(App::DeactivateTarget::Supplier, s.id, s.name);
                else
                    app.set_supplier_active(s.id, true);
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
}

} // namespace pos::ui
