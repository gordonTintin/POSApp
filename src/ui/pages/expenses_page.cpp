// Expenses page: operating expenses for a date range, with category totals.
//
// A dedicated surface (Stage 9). Reads ExpenseRepository::list /
// totals_by_category; recording is manager-only and forwarded to
// App::open_record_expense / App::record_expense.
#include "ui/App.h"

#include <cstdio>
#include <string>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_expenses_page(App& app) {
    using namespace ui;

    if (app.expenses_dirty_) app.refresh_expenses();

    const bool manager = app.is_manager();

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Expenses");
    // Range presets; typing a date switches back to "custom".
    if (ImGui::Button("Today##expr")) app.set_expense_range_today();
    ImGui::SameLine();
    if (ImGui::Button("This month##expr")) app.set_expense_range_month();
    ImGui::SameLine();
    ImGui::TextUnformatted(app.exp_range_index_ == 1 ? "(today)"
                           : app.exp_range_index_ == 2 ? "(this month)"
                                                       : "(custom)");
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::InputText("##exp_from", app.exp_from_, sizeof app.exp_from_,
                         ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.exp_range_index_ = 0;
        app.expenses_dirty_ = true;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("to");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::InputText("##exp_to", app.exp_to_, sizeof app.exp_to_,
                         ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.exp_range_index_ = 0;
        app.expenses_dirty_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh##exp")) app.expenses_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();
    ImGui::BeginDisabled(!manager);
    if (ImGui::Button("Record expense")) app.open_record_expense();
    ImGui::EndDisabled();

    if (app.expenses_error_) {
        error_state(app.expenses_message_.c_str());
        return;
    }

    // ---- Total card ------------------------------------------------------
    char total_buf[32];
    metric_card("Total expenses", money_buf(total_buf, app.expense_grand_cents_),
                "for the selected range", tok::warning);

    // ---- Category totals -------------------------------------------------
    section_heading("By category");
    if (app.expense_totals_.empty()) {
        empty_state("No expenses in this range");
    } else if (ImGui::BeginTable("##expense_totals", 3, kTableFlags)) {
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableHeadersRow();
        for (const auto& t : app.expense_totals_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(t.category.c_str());
            ImGui::TableNextColumn();
            right_text(std::to_string(t.count).c_str());
            ImGui::TableNextColumn();
            right_text(money_buf(total_buf, t.total_cents));
        }
        ImGui::EndTable();
    }

    // ---- Expense list ----------------------------------------------------
    section_heading("Expenses");
    if (app.expense_rows_.empty()) {
        empty_state("No expense entries");
    } else if (ImGui::BeginTable("##expenses", 8, kSmartTableFlags, smart_table_height(static_cast<int>(app.expense_rows_.size()), false, 300.0f))) {
        ImGui::TableSetupColumn("Date", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Payee", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("Method", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Amount", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("By", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 84.0f);
        ImGui::TableHeadersRow();
        char amount_buf[32];
        for (const auto& e : app.expense_rows_) {
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(e.id));
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.expense_date.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.category.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.title.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.payee.empty() ? "—" : e.payee.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.method.c_str());
            ImGui::TableNextColumn(); right_text(money_buf(amount_buf, e.amount_cents));
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.created_by_username.c_str());
            ImGui::TableNextColumn();
            // 19b-2: "Reverse", not "Edit" -- the amount is never overwritten.
            ImGui::BeginDisabled(!manager);
            if (ImGui::SmallButton(app.expense_reverse_selected_id_ == e.id ? "Selected"
                                                                            : "Reverse"))
                app.expense_reverse_selected_id_ = e.id;
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- Reverse an expense (reason required) ----------------------------
    // A correction is a reversal plus a new expense; the original row and its
    // amount never change. Matches the Payments reversal panel.
    section_heading("Reverse an expense");
    if (!manager) {
        perm_denied("Reversing an expense requires the Manager role.");
    } else {
        pos::db::Expense chosen;
        bool found = false;
        for (const auto& e : app.expense_rows_)
            if (e.id == app.expense_reverse_selected_id_) { chosen = e; found = true; }

        if (!found) {
            empty_state("No expense selected", "Select Reverse on a row above.");
        } else {
            const std::int64_t rev = app.expense_reversed_cents(chosen.id);
            const std::int64_t rem = chosen.amount_cents - rev;
            char amt_buf[32], rev_buf[32], rem_buf[32];
            ImGui::Text("Expense #%lld · %s · %s",
                        static_cast<long long>(chosen.id), chosen.title.c_str(),
                        chosen.expense_date.c_str());
            ImGui::Text("Amount %s  ·  reversed %s  ·  remaining %s",
                        money_buf(amt_buf, chosen.amount_cents), money_buf(rev_buf, rev),
                        money_buf(rem_buf, rem));
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted(
                "To fix a typo, reverse this expense and record the corrected one.");
            ImGui::PopStyleColor();

            ImGui::SetNextItemWidth(120.0f);
            ImGui::InputTextWithHint("##exp_rev_amount", "amount",
                                     app.expense_reverse_amount_,
                                     sizeof app.expense_reverse_amount_);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(360.0f);
            ImGui::InputTextWithHint("##exp_rev_reason",
                                     "Reason (required; shown here and audited)",
                                     app.expense_reverse_reason_,
                                     sizeof app.expense_reverse_reason_);
            ImGui::SameLine();
            ImGui::BeginDisabled(rem <= 0 || app.expense_reverse_reason_[0] == '\0');
            if (ImGui::Button("Reverse", ImVec2(120.0f, 0.0f)))
                app.reverse_selected_expense();
            ImGui::EndDisabled();

            // The reversals of this expense: amount, who, when, why.
            bool any = false;
            for (const auto& r : app.expense_reversals_) {
                if (r.expense_id != chosen.id) continue;
                any = true;
                char b[32];
                ImGui::Text("  %s  %s  by %s  — %s", r.created_at.c_str(),
                            money_buf(b, r.amount_cents), r.reversed_by_username.c_str(),
                            r.reason.c_str());
            }
            if (!any) {
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                ImGui::TextUnformatted("No reversals on this expense.");
                ImGui::PopStyleColor();
            }
        }
    }

    draw_expense_form(app);

    if (!app.expenses_message_.empty() && !app.expenses_error_) {
        ImGui::Spacing();
        msg_line(app.expenses_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
