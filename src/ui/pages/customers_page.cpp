// Customers page: credit accounts.
//
// Stage 16. The balance is derived from customer_ledger, never stored, so the
// table, the ledger view and the checkout credit check agree by construction.
// Recording a payment writes a customer_ledger PAYMENT row plus the linked
// inbound payments row; reversing it uses the shared reversals table
// (entity_type = 'CUSTOMER_PAYMENT') and writes a compensating ledger entry.
#include "ui/App.h"

#include <cstdio>
#include <string>
#include <vector>

#include "db/PaymentRepository.h"
#include "ui/ui_common.h"

namespace pos::ui {

void draw_customers_page(App& app) {
    using namespace ui;

    if (app.customers_dirty_) app.refresh_customers();

    const bool manager = app.is_manager();

    section_heading("Customers");
    if (ImGui::Button("Refresh##cust")) app.customers_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();
    ImGui::BeginDisabled(!manager);
    // Stage 23-1a: New customer opens the small create/edit modal (the inline
    // form used to sit below the fold, which read as a dead button).
    if (ImGui::Button("New customer")) {
        app.clear_customer_form();
        app.customer_form_visible_ = true;
    }
    ImGui::EndDisabled();

    // ---- List ------------------------------------------------------------
    if (app.customer_rows_.empty()) {
        empty_state("No customers yet",
                    "Create a customer to charge a sale to their account.");
    } else if (ImGui::BeginTable("##customers", 5, kSmartTableFlags, smart_table_height(static_cast<int>(app.customer_rows_.size()), false, 240.0f))) {
        ImGui::TableSetupColumn("Customer", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Phone", ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("Credit limit", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Balance", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableHeadersRow();
        char limit_buf[32], bal_buf[32];
        for (const auto& c : app.customer_rows_) {
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(c.id));
            ImGui::TableNextColumn();
            if (ImGui::Selectable(c.name.c_str(), app.customer_selected_id_ == c.id,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowOverlap)) {
                app.select_customer(c.id);
            }
            if (!c.is_active) { ImGui::SameLine(); state_badge("inactive", tok::text_dim); }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(c.phone.empty() ? "—" : c.phone.c_str());
            ImGui::TableNextColumn();
            right_text(c.credit_limit_cents == 0 ? "no credit"
                                                 : money_buf(limit_buf, c.credit_limit_cents));
            ImGui::TableNextColumn();
            if (c.balance_cents > 0) ImGui::PushStyleColor(ImGuiCol_Text, tok::warning);
            right_text(money_buf(bal_buf, c.balance_cents));
            if (c.balance_cents > 0) ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!manager);
            if (ImGui::SmallButton("Edit")) {
                app.open_edit_customer(c.id);
                app.customer_form_visible_ = true;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- Create / edit (small modal, Stage 23-1a + 23-4 wrapper) ---------
    if (app.customer_form_visible_) {
        const char* const kPopup = "New customer##customer_form";
        if (BeginSmallModal(kPopup, 480.0f)) {
            big_text(app.customer_form_id_ == 0 ? "New customer" : "Edit customer",
                     tok::text, 1.25f);
            ImGui::Separator();
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputTextWithHint("Name", "customer name", app.cust_name_, sizeof app.cust_name_);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(160.0f);
            ImGui::InputTextWithHint("Phone", "optional", app.cust_phone_, sizeof app.cust_phone_);
            ImGui::SetNextItemWidth(160.0f);
            ImGui::InputTextWithHint("Credit limit (cents)", "0 = no credit",
                                     app.cust_limit_buf_, sizeof app.cust_limit_buf_);
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted("0 = no credit: this customer cannot charge to account.");
            ImGui::PopStyleColor();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("Notes", "optional", app.cust_notes_, sizeof app.cust_notes_);
            ImGui::Spacing();
            ImGui::BeginDisabled(!manager);
            if (PrimaryButton(app.customer_form_id_ == 0 ? "Create customer" : "Save customer",
                              ImVec2(140.0f, 0.0f))) {
                app.save_customer();
                if (!app.customers_error_) {
                    app.customer_form_visible_ = false;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndDisabled();
            if (!app.customers_message_.empty() && app.customers_error_) {
                ImGui::Spacing();
                msg_line(app.customers_message_, true);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
                app.customer_form_visible_ = false;
                ImGui::CloseCurrentPopup();
            }
            EndSmallModal();
        } else {
            app.customer_form_visible_ = false;
        }
    }


    // ---- Selected customer: balance, payment, ledger, reversal ----------
    section_heading("Account");
    if (app.customer_selected_id_ <= 0) {
        empty_state("No customer selected", "Pick a customer above to see their account.");
    } else {
        char bal_buf[32];
        ImGui::Text("Balance: %s", money_buf(bal_buf, app.customer_balance_cents_));

        // Record a payment (the cash really is received at the till).
        ImGui::SetNextItemWidth(160.0f);
        ImGui::InputTextWithHint("##cust_pay", "amount (cents)", app.cust_pay_amount_,
                                 sizeof app.cust_pay_amount_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::Combo("Method##cust_pay", &app.cust_pay_method_index_,
                     pos::db::kPaymentMethods, IM_ARRAYSIZE(pos::db::kPaymentMethods));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::InputTextWithHint("##cust_pay_ref", "external ref", app.cust_pay_ref_,
                                 sizeof app.cust_pay_ref_);
        ImGui::SameLine();
        ImGui::BeginDisabled(!manager || app.customer_balance_cents_ <= 0);
        if (ImGui::Button("Record payment")) app.record_customer_payment();
        ImGui::EndDisabled();

        if (!app.customers_message_.empty()) {
            ImGui::Spacing();
            msg_line(app.customers_message_, app.customers_error_);
        }

        if (app.customer_ledger_.empty()) {
            empty_state("No ledger entries");
        } else if (ImGui::BeginTable("##cust_ledger", 6, kTableFlags)) {
            ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, 160.0f);
            ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableSetupColumn("Sale", ImGuiTableColumnFlags_WidthFixed, 70.0f);
            ImGui::TableSetupColumn("Amount", ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableSetupColumn("Reversed", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableHeadersRow();
            char amt_buf[32], rev_buf[32];
            for (const auto& l : app.customer_ledger_) {
                ImGui::TableNextRow();
                ImGui::PushID(static_cast<int>(l.id));
                ImGui::TableNextColumn(); ImGui::TextUnformatted(l.created_at.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(l.kind.c_str());
                ImGui::TableNextColumn();
                if (l.sale_id > 0) ImGui::Text("%lld", static_cast<long long>(l.sale_id));
                else ImGui::TextUnformatted("—");
                ImGui::TableNextColumn(); right_text(money_buf(amt_buf, l.amount_cents));
                ImGui::TableNextColumn();
                if (l.reversed_cents > 0) right_text(money_buf(rev_buf, l.reversed_cents));
                else right_text("—");
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(!manager || l.kind != "PAYMENT" ||
                                     l.reversed_cents >= -l.amount_cents);
                if (ImGui::SmallButton("Reverse")) {
                    app.cust_reverse_ledger_id_ = l.id;
                    const std::int64_t remaining = -l.amount_cents - l.reversed_cents;
                    std::snprintf(app.cust_reverse_amount_, sizeof app.cust_reverse_amount_,
                                  "%lld", static_cast<long long>(remaining));
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        // ---- Reverse a customer payment (reason required) ----------------
        section_heading("Reverse a customer payment");
        if (!manager) {
            perm_denied("Reversing a customer payment requires the Manager role.");
        } else if (app.cust_reverse_ledger_id_ <= 0) {
            empty_state("No payment selected", "Press Reverse on a PAYMENT row above.");
        } else {
            ImGui::SetNextItemWidth(140.0f);
            ImGui::InputText("##cust_rev_amount", app.cust_reverse_amount_,
                             sizeof app.cust_reverse_amount_);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(360.0f);
            ImGui::InputTextWithHint("##cust_rev_reason", "Reason (required; shown in the ledger)",
                                     app.cust_reverse_reason_, sizeof app.cust_reverse_reason_);
            ImGui::SameLine();
            ImGui::BeginDisabled(app.cust_reverse_reason_[0] == '\0');
            if (ImGui::Button("Reverse payment")) {
                app.confirm_reverse_customer_.open(
                    "Reverse customer payment #" +
                        std::to_string(app.cust_reverse_ledger_id_) + "?",
                    "Cash already received is netted back out of the day totals and the "
                    "customer owes the reversed amount again. A reason is recorded.",
                    "Reverse");
            }
            ImGui::EndDisabled();
        }

        // Reversal history with reasons (also on the Payments page).
        if (!app.customer_ledger_.empty()) {
            bool any = false;
            for (const auto& l : app.customer_ledger_) if (l.reversed_cents > 0) any = true;
            if (any) {
                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                ImGui::TextUnformatted("Reversed payments: see the Payments page for the reason, "
                                       "who and when.");
                ImGui::PopStyleColor();
            }
        }
    }

    if (!app.customers_message_.empty() && app.customer_selected_id_ <= 0) {
        ImGui::Spacing();
        msg_line(app.customers_message_, app.customers_error_);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
