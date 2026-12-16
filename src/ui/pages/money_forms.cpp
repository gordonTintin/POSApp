// Modal editors for the money pages: record a payment, record an expense and
// create/edit a due reminder. Validation and writes stay in App actions /
// repositories; the modals only gather input and show the pending payload.
#include "ui/App.h"

#include <string>
#include <vector>

#include "db/PaymentRepository.h"   // kPaymentMethods
#include "ui/ui_common.h"

namespace pos::ui {

// ---------------------------------------------------------------------------
// Record payment
// ---------------------------------------------------------------------------
void draw_payment_form(App& app) {
    using namespace ui;
    if (!app.pay_form_visible_) return;

    if (!BeginSmallModal("Record payment", 480.0f)) {
        app.pay_form_visible_ = false;
        return;
    }

    const bool outbound = app.pay_direction_index_ == 1;

    section_heading("Direction");
    ImGui::RadioButton("Inbound (customer)", &app.pay_direction_index_, 0);
    ImGui::SameLine();
    ImGui::BeginDisabled(!app.is_manager());
    ImGui::RadioButton("Outbound (supplier)", &app.pay_direction_index_, 1);
    ImGui::EndDisabled();

    section_heading("Reference");
    if (outbound) {
        std::vector<std::string> sup_names{"Supplier bill (unlinked)"};
        for (const auto& s : app.suppliers_)
            if (s.is_active) sup_names.push_back(s.name);
        std::vector<const char*> sup_ptrs;
        for (const auto& n : sup_names) sup_ptrs.push_back(n.c_str());
        if (app.pay_supplier_index_ >= static_cast<int>(sup_ptrs.size()))
            app.pay_supplier_index_ = 0;
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::Combo("Supplier##pay", &app.pay_supplier_index_, sup_ptrs.data(),
                     static_cast<int>(sup_ptrs.size()));
    } else {
        std::vector<std::string> rem_names{"Unlinked collection"};
        for (const auto& r : app.pay_open_reminders_)
            rem_names.push_back(r.party_name + "  (" + r.due_date + ")");
        std::vector<const char*> rem_ptrs;
        for (const auto& n : rem_names) rem_ptrs.push_back(n.c_str());
        if (app.pay_reminder_index_ >= static_cast<int>(rem_ptrs.size()))
            app.pay_reminder_index_ = 0;
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::Combo("Due reminder##pay", &app.pay_reminder_index_, rem_ptrs.data(),
                     static_cast<int>(rem_ptrs.size()));
    }

    section_heading("Amount");
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("Amount (cents)", "e.g. 1250", app.pay_amount_buf_,
                             sizeof app.pay_amount_buf_);
    {
        char amount_buf[32];
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::Text("= %s", money_buf(amount_buf, App::parse_i64(app.pay_amount_buf_)));
        ImGui::PopStyleColor();
    }
    ImGui::SetNextItemWidth(180.0f);
    ImGui::Combo("Method", &app.pay_method_index_, pos::db::kPaymentMethods,
                 IM_ARRAYSIZE(pos::db::kPaymentMethods));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("External ref##pay", "optional (M-Pesa code, cheque no.)",
                             app.pay_external_ref_, sizeof app.pay_external_ref_);

    ImGui::Spacing();
    ImGui::Separator();
    if (PrimaryButton("Record", ImVec2(140.0f, 0.0f))) app.record_payment();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
        app.pay_form_visible_ = false;
        ImGui::CloseCurrentPopup();
    }
    EndSmallModal();
}

// ---------------------------------------------------------------------------
// Record expense
// ---------------------------------------------------------------------------
void draw_expense_form(App& app) {
    using namespace ui;
    if (!app.expense_form_visible_) return;

    if (!BeginSmallModal("Record expense", 520.0f)) {
        app.expense_form_visible_ = false;
        return;
    }

    section_heading("Details");
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("Category", "e.g. Rent", app.exp_category_,
                             sizeof app.exp_category_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("Title", "e.g. December rent", app.exp_title_,
                             sizeof app.exp_title_);

    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("Amount (cents)", "e.g. 150000", app.exp_amount_buf_,
                             sizeof app.exp_amount_buf_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180.0f);
    ImGui::Combo("Method##exp", &app.exp_method_index_, pos::db::kPaymentMethods,
                 IM_ARRAYSIZE(pos::db::kPaymentMethods));

    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("Payee", "optional", app.exp_payee_, sizeof app.exp_payee_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    ImGui::InputTextWithHint("Date##exp", "YYYY-MM-DD", app.exp_date_, sizeof app.exp_date_);

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("Notes##exp", "optional", app.exp_notes_, sizeof app.exp_notes_);

    ImGui::Spacing();
    ImGui::Separator();
    if (PrimaryButton("Record", ImVec2(140.0f, 0.0f))) app.record_expense();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
        app.expense_form_visible_ = false;
        ImGui::CloseCurrentPopup();
    }
    EndSmallModal();
}

// ---------------------------------------------------------------------------
// Due reminder (create / edit)
// ---------------------------------------------------------------------------
void draw_reminder_form(App& app) {
    using namespace ui;
    if (!app.reminder_form_visible_) return;

    const bool editing = app.reminder_editing_id_ != 0;
    const char* const kPopup = "Due reminder";

    if (!BeginSmallModal(kPopup, 480.0f)) {
        app.reminder_form_visible_ = false;
        return;
    }

    big_text(editing ? "Edit due reminder" : "New due reminder", tok::text, 1.3f);
    ImGui::Separator();

    ImGui::RadioButton("Customer owes us", &app.reminder_party_index_, 0);
    ImGui::SameLine();
    ImGui::RadioButton("We owe supplier", &app.reminder_party_index_, 1);

    ImGui::SetNextItemWidth(280.0f);
    ImGui::InputTextWithHint("Party", "customer or supplier name",
                             app.reminder_party_name_, sizeof app.reminder_party_name_);

    if (app.reminder_party_index_ == 1) {
        std::vector<std::string> sup_names{"Pick supplier"};
        for (const auto& s : app.suppliers_) sup_names.push_back(s.name);
        std::vector<const char*> sup_ptrs;
        for (const auto& n : sup_names) sup_ptrs.push_back(n.c_str());
        if (app.reminder_supplier_index_ >= static_cast<int>(sup_ptrs.size()))
            app.reminder_supplier_index_ = 0;
        ImGui::SetNextItemWidth(280.0f);
        ImGui::Combo("Supplier link", &app.reminder_supplier_index_, sup_ptrs.data(),
                     static_cast<int>(sup_ptrs.size()));
    }

    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("Reference code", "optional", app.reminder_reference_,
                             sizeof app.reminder_reference_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    ImGui::InputTextWithHint("Due date", "YYYY-MM-DD", app.reminder_due_date_,
                             sizeof app.reminder_due_date_);

    ImGui::SetNextItemWidth(160.0f);
    ImGui::BeginDisabled(editing);   // the balance moves only via payments after creation
    ImGui::InputTextWithHint("Total (cents)", "e.g. 50000", app.reminder_total_buf_,
                             sizeof app.reminder_total_buf_);
    ImGui::EndDisabled();

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("Notes##rem", "optional", app.reminder_notes_,
                             sizeof app.reminder_notes_);

    ImGui::Spacing();
    ImGui::Separator();
    if (PrimaryButton(editing ? "Save changes" : "Create", ImVec2(160.0f, 0.0f)))
        app.save_reminder();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
        app.reminder_form_visible_ = false;
        app.reminder_editing_id_ = 0;
        ImGui::CloseCurrentPopup();
    }
    EndSmallModal();
}

} // namespace pos::ui
