// Due reminders page: customer/supplier credit and the overdue sweep.
//
// A dedicated surface (Stage 9). Reads DueReminderRepository::list/open; create
// and edit are manager-only and forwarded to App::open_create_reminder /
// open_edit_reminder / save_reminder / mark_reminders_overdue.
#include "ui/App.h"

#include <cstdio>
#include <string>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_due_reminders_page(App& app) {
    using namespace ui;

    if (app.reminders_dirty_) app.refresh_reminders();

    const bool manager = app.is_manager();

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Due reminders");
    if (ImGui::Button("Refresh##dues")) app.reminders_dirty_ = true;
    ImGui::SameLine();
    ImGui::Checkbox("Show paid##dues", &app.reminders_show_paid_);
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();
    ImGui::BeginDisabled(!manager);
    if (ImGui::Button("New reminder")) app.open_create_reminder();
    ImGui::SameLine();
    // Sweeps every PENDING reminder past its due date: confirm first.
    if (ImGui::Button("Mark overdue"))
        app.confirm_mark_overdue_.open(
            "Mark past-due reminders as OVERDUE?",
            "Every PENDING reminder whose due date has passed becomes OVERDUE. "
            "This is audited and cannot be undone in bulk.");
    ImGui::EndDisabled();
    if (app.confirm_mark_overdue_.wait()) app.mark_reminders_overdue();
    if (!manager) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Manager role required for reminders.");
        ImGui::PopStyleColor();
    }

    if (app.reminders_error_) {
        error_state(app.reminders_message_.c_str());
        return;
    }

    // ---- Table -----------------------------------------------------------
    if (app.reminder_rows_.empty()) {
        empty_state("No due reminders",
                    "Credit owed to the shop or by the shop appears here.");
    } else if (ImGui::BeginTable("##reminders", 8, kSmartTableFlags, smart_table_height(static_cast<int>(app.reminder_rows_.size()), false, 200.0f))) {
        ImGui::TableSetupColumn("Party", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableSetupColumn("Reference", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("Due date", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Balance", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableHeadersRow();

        char total_buf[32], balance_buf[32];
        int row = 0;
        for (const auto& r : app.reminder_rows_) {
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(r.id));

            ImGui::TableNextColumn();
            if (ImGui::Selectable(r.party_name.c_str(),
                                  app.reminder_selected_ == row,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowOverlap)) {
                app.reminder_selected_ = row;
                app.reminder_selected_id_ = r.id;
            }
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.party_type.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(r.reference_code.empty() ? "—" : r.reference_code.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.due_date.c_str());
            ImGui::TableNextColumn(); right_text(money_buf(total_buf, r.total_amount_cents));
            ImGui::TableNextColumn(); right_text(money_buf(balance_buf, r.balance_due_cents));
            ImGui::TableNextColumn();
            if (r.status == "PAID")         state_badge("PAID", tok::success);
            else if (r.status == "OVERDUE") state_badge("OVERDUE", tok::error);
            else                            state_badge("PENDING", tok::warning);
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!manager);
            if (ImGui::SmallButton("Edit")) app.open_edit_reminder(r.id);
            ImGui::EndDisabled();

            ImGui::PopID();
            ++row;
        }
        ImGui::EndTable();
    }

    // ---- Selected reminder: record payment against its balance -----------
    section_heading("Selected reminder");
    if (app.reminder_selected_id_ <= 0) {
        empty_state("No reminder selected",
                    "Pick a reminder above to record a payment against its balance.");
    } else if (!manager) {
        perm_denied("Recording payments requires the Manager role.");
    } else {
        if (ImGui::Button("Record payment against this reminder")) {
            app.open_record_payment_for_reminder(app.reminder_selected_id_);
            app.go_to(PageId::Payments);
        }
    }

    draw_reminder_form(app);

    if (!app.reminders_message_.empty() && !app.reminders_error_) {
        ImGui::Spacing();
        msg_line(app.reminders_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
