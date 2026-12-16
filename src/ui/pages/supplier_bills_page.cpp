// Supplier Bills page: what the shop owes each supplier.
//
// Stage 17c. Create a bill (raises the supplier balance), pay part or all of it
// (cash out: never a day_receipts receipt), and reverse a payment with a reason
// (shown in this page's reversal log and stored in the shared reversals table as
// SUPPLIER_BILL_PAYMENT). Writes stay in App actions / SupplierBillRepository.
#include "ui/App.h"

#include <cstdio>
#include <string>
#include <vector>

#include "db/PaymentRepository.h"
#include "ui/ui_common.h"

namespace pos::ui {
namespace {

ImVec4 status_color(const std::string& status) {
    return status == "PAID"      ? ui::tok::success
           : status == "CANCELLED" ? ui::tok::text_dim
                                   : ui::tok::warning;   // OPEN
}

} // namespace

void draw_supplier_bills_page(App& app) {
    using namespace ui;

    if (app.bills_dirty_) app.refresh_supplier_bills();

    const bool manager = app.is_manager();

    section_heading("Supplier bills");
    if (ImGui::Button("Refresh##bill")) app.bills_dirty_ = true;
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");

    if (app.bills_error_) {
        error_state(app.bills_message_.c_str());
        return;
    }

    // ---- List ------------------------------------------------------------
    if (app.bill_rows_.empty()) {
        empty_state("No supplier bills yet", "Create a bill to record what the shop owes.");
    } else if (ImGui::BeginTable("##bills", 6, kSmartTableFlags, smart_table_height(static_cast<int>(app.bill_rows_.size()), false, 400.0f))) {
        ImGui::TableSetupColumn("Reference", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Supplier", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Balance", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Due", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableHeadersRow();
        char total_buf[32], bal_buf[32];
        for (const auto& b : app.bill_rows_) {
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(b.id));
            ImGui::TableNextColumn();
            if (ImGui::Selectable(b.reference.c_str(), app.bill_selected_id_ == b.id,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowOverlap)) {
                app.select_supplier_bill(b.id);
            }
            ImGui::TableNextColumn(); ImGui::TextUnformatted(b.supplier_name.c_str());
            ImGui::TableNextColumn(); state_badge(b.status.c_str(), status_color(b.status));
            ImGui::TableNextColumn(); right_text(money_buf(total_buf, b.total_amount_cents));
            ImGui::TableNextColumn(); right_text(money_buf(bal_buf, b.balance_due_cents));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(b.due_date.empty() ? "—" : b.due_date.c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- Create ----------------------------------------------------------
    section_heading("New bill");
    std::vector<std::string> sup_names{"Choose supplier…"};
    for (const auto& s : app.suppliers_)
        if (s.is_active) sup_names.push_back(s.name);
    std::vector<const char*> sup_ptrs;
    for (const auto& n : sup_names) sup_ptrs.push_back(n.c_str());
    if (app.bill_supplier_index_ >= static_cast<int>(sup_ptrs.size())) app.bill_supplier_index_ = 0;
    ImGui::BeginDisabled(!manager);
    ImGui::SetNextItemWidth(200.0f);
    ImGui::Combo("Supplier##bill", &app.bill_supplier_index_, sup_ptrs.data(),
                 static_cast<int>(sup_ptrs.size()));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Total (cents)", "5000", app.bill_total_, sizeof app.bill_total_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Bill date", "YYYY-MM-DD", app.bill_date_, sizeof app.bill_date_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Due date", "optional", app.bill_due_date_, sizeof app.bill_due_date_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Reference", "optional", app.bill_reference_, sizeof app.bill_reference_);
    ImGui::SameLine();
    if (ImGui::Button("Create bill")) app.create_supplier_bill();
    ImGui::EndDisabled();

    // ---- Selected bill: pay / reverse ------------------------------------
    section_heading("Selected bill");
    pos::db::SupplierBill bill;
    bool found = false;
    if (app.bill_selected_id_ > 0) {
        const auto loaded = app.supplier_bills_repo_.find_by_id(app.bill_selected_id_);
        if (loaded) { bill = *loaded; found = true; }
    }
    if (!found) {
        empty_state("No bill selected", "Pick a bill above to pay it or reverse a payment.");
    } else {
        char bal_buf[32];
        ImGui::Text("%s · %s · balance %s", bill.reference.c_str(),
                    bill.supplier_name.c_str(), money_buf(bal_buf, bill.balance_due_cents));

        // Pay.
        ImGui::SetNextItemWidth(140.0f);
        ImGui::InputTextWithHint("##bill_pay", "amount (cents)", app.bill_pay_amount_,
                                 sizeof app.bill_pay_amount_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::Combo("Method##bill_pay", &app.bill_pay_method_index_,
                     pos::db::kPaymentMethods, IM_ARRAYSIZE(pos::db::kPaymentMethods));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150.0f);
        ImGui::InputTextWithHint("##bill_pay_ref", "external ref", app.bill_pay_ref_,
                                 sizeof app.bill_pay_ref_);
        ImGui::SameLine();
        ImGui::BeginDisabled(!manager || bill.status != "OPEN" || bill.balance_due_cents <= 0);
        if (ImGui::Button("Record payment")) app.pay_supplier_bill();
        ImGui::EndDisabled();

        // Payments and reversals.
        if (!bill.payment_rows.empty() &&
            ImGui::BeginTable("##bill_payments", 6, kTableFlags)) {
            ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, 160.0f);
            ImGui::TableSetupColumn("Method", ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableSetupColumn("Amount", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("Reversed", ImGuiTableColumnFlags_WidthFixed, 100.0f);
            ImGui::TableSetupColumn("Reason", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableHeadersRow();
            char amt_buf[32], rev_buf[32];
            for (const auto& p : bill.payment_rows) {
                ImGui::TableNextRow();
                ImGui::PushID(static_cast<int>(p.id));
                ImGui::TableNextColumn(); ImGui::TextUnformatted(p.paid_at.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(p.method.c_str());
                ImGui::TableNextColumn(); right_text(money_buf(amt_buf, p.amount_cents));
                ImGui::TableNextColumn();
                if (p.reversed_cents > 0) right_text(money_buf(rev_buf, p.reversed_cents));
                else right_text("—");
                ImGui::TableNextColumn();
                // The latest reversal reason for this payment, shown on screen
                // rather than only in the audit log.
                std::string reason;
                for (const auto& r : app.bill_reversals_)
                    if (r.entity_id == p.id) reason = r.reason;
                ImGui::TextUnformatted(reason.empty() ? "—" : reason.c_str());
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(!manager || p.reversed_cents >= p.amount_cents);
                if (ImGui::SmallButton("Reverse")) {
                    app.bill_reverse_payment_id_ = p.id;
                    const std::int64_t remaining = p.amount_cents - p.reversed_cents;
                    std::snprintf(app.bill_reverse_amount_, sizeof app.bill_reverse_amount_,
                                  "%lld", static_cast<long long>(remaining));
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        if (app.bill_reverse_payment_id_ > 0) {
            ImGui::Spacing();
            ImGui::SetNextItemWidth(140.0f);
            ImGui::InputText("##bill_rev_amt", app.bill_reverse_amount_,
                             sizeof app.bill_reverse_amount_);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(320.0f);
            ImGui::InputTextWithHint("##bill_rev_reason", "Reason (required; shown above)",
                                     app.bill_reverse_reason_, sizeof app.bill_reverse_reason_);
            ImGui::SameLine();
            ImGui::BeginDisabled(app.bill_reverse_reason_[0] == '\0');
            if (ImGui::Button("Reverse payment"))
                app.confirm_reverse_bill_.open(
                    "Reverse supplier bill payment #" +
                        std::to_string(app.bill_reverse_payment_id_) + "?",
                    "The shop owes the supplier the reversed part again.", "Reverse");
            ImGui::EndDisabled();
        }
    }

    if (!app.bills_message_.empty() && !app.bills_error_) {
        ImGui::Spacing();
        msg_line(app.bills_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
