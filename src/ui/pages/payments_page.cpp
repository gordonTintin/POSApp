// Payments page: the money ledger (customer collections and supplier payments).
//
// A dedicated surface (Stage 9). Lists PaymentRepository::list() for the
// selected UTC day and forwards to App::open_record_payment /
// App::record_payment. Outbound supplier payments are manager-only — the UI
// mirrors the repository rule, which stays authoritative.
#include "ui/App.h"

#include <algorithm>
#include <cstdio>
#include <string>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_payments_page(App& app) {
    using namespace ui;
    BeginPageBody("##page_body");
    using namespace ui;

    if (app.payments_dirty_) app.refresh_payments();

    const bool manager = app.is_manager();

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Payments");
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::InputText("##pay_date", app.pay_date_, sizeof app.pay_date_,
                         ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.payments_dirty_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh##pay")) app.payments_dirty_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Today##pay")) {
        std::snprintf(app.pay_date_, sizeof app.pay_date_, "%s", app.today_iso().c_str());
        if (app.pay_range_on_ && app.pay_from_[0] == '\0') {
            std::snprintf(app.pay_from_, sizeof app.pay_from_, "%s", app.pay_date_);
            std::snprintf(app.pay_to_, sizeof app.pay_to_, "%s", app.pay_date_);
        }
        app.payments_dirty_ = true;
    }
    ImGui::SameLine();
    // 19c-3: range + method filters. Range is opt-in; the single-day control
    // stays the default. Both use the same inclusive range predicate as Reports.
    if (ImGui::Checkbox("Range##pay", &app.pay_range_on_)) app.payments_dirty_ = true;
    if (app.pay_range_on_) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        if (ImGui::InputText("##pay_from", app.pay_from_, sizeof app.pay_from_,
                             ImGuiInputTextFlags_EnterReturnsTrue))
            app.payments_dirty_ = true;
        ImGui::SameLine();
        ImGui::TextUnformatted("to");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        if (ImGui::InputText("##pay_to", app.pay_to_, sizeof app.pay_to_,
                             ImGuiInputTextFlags_EnterReturnsTrue))
            app.payments_dirty_ = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    {
        static const char* const kMethods[] = {"All methods", "CASH", "MOBILE_MONEY", "CARD",
                                               "BANK_TRANSFER"};
        if (ImGui::Combo("##pay_method", &app.pay_method_filter_, kMethods, 5))
            app.payments_dirty_ = true;
    }
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();
    if (ImGui::Button("Record payment")) app.open_record_payment();
    if (!manager) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Cashier: inbound collections only.");
        ImGui::PopStyleColor();
    }

    if (app.payments_error_) {
        error_state(app.payments_message_.c_str());
        return;
    }

    // ---- Day summary: gross, reversals, net ------------------------------
    section_heading("Summary for the day");
    {
        char gross_buf[32], rev_buf[32], net_buf[32];
        const std::int64_t net = app.pay_inbound_cents_ - app.pay_reversal_total_;
        if (ImGui::BeginTable("##pay_cards", 3, kTableFlags)) {
            for (int i = 0; i < 3; ++i)
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            metric_card("Gross receipts", money_buf(gross_buf, app.pay_inbound_cents_),
                        "inbound collections", tok::info);
            ImGui::TableNextColumn();
            // Reversals are shown as a positive figure and subtracted in Net.
            metric_card("Reversals", money_buf(rev_buf, app.pay_reversal_total_),
                        "subtracted from net", tok::warning);
            ImGui::TableNextColumn();
            metric_card("Net receipts", money_buf(net_buf, net), "gross - reversals", tok::success);
            ImGui::EndTable();
        }

        if (ImGui::BeginTable("##pay_summary", 4, kTableFlags)) {
            ImGui::TableSetupColumn("Method", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Payments", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("Gross", ImGuiTableColumnFlags_WidthFixed, 150.0f);
            ImGui::TableSetupColumn("Reversals", ImGuiTableColumnFlags_WidthFixed, 150.0f);
            ImGui::TableHeadersRow();
            for (int i = 0; i < 4; ++i) {
                int n = 0;
                std::int64_t rev = 0;
                for (const auto& p : app.payment_rows_)
                    if (p.method == pos::db::kPaymentMethods[i]) ++n;
                for (const auto& r : app.pay_reversals_) {
                    if (r.entity_type != pos::db::reversal::kPayment) continue;
                    for (const auto& p : app.payment_rows_)
                        if (p.id == r.entity_id && p.method == pos::db::kPaymentMethods[i])
                            rev += r.amount_cents;
                }
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(pos::db::kPaymentMethods[i]);
                ImGui::TableNextColumn();
                right_text(std::to_string(n).c_str());
                ImGui::TableNextColumn();
                char buf[32];
                right_text(money_buf(buf, app.pay_method_totals_[i]));
                ImGui::TableNextColumn();
                right_text(money_buf(buf, rev));
            }
            ImGui::EndTable();
        }
    }

    // ---- Table -----------------------------------------------------------
    if (app.payment_rows_.empty()) {
        empty_state("No payments for this date",
                    "Checkout collections and supplier payments appear here.");
    } else if (ImGui::BeginTable("##payments", 8, kSmartTableFlags, smart_table_height(static_cast<int>(app.payment_rows_.size())))) {
        ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Direction", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Reference", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Method", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Amount", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Recorded by", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Reversed", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableHeadersRow();

        for (const auto& p : app.payment_rows_) {
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(p.id));
            char amount_buf[32];

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(p.paid_at.c_str());
            ImGui::TableNextColumn();
            const bool inbound = p.direction == "INBOUND_CUSTOMER";
            state_badge(inbound ? "INBOUND" : "OUTBOUND",
                        inbound ? tok::success : tok::warning);
            ImGui::TableNextColumn();
            ImGui::Text("%s #%lld", p.reference_type.c_str(),
                        static_cast<long long>(p.reference_id));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(p.method.c_str());
            ImGui::TableNextColumn();
            right_text(money_buf(amount_buf, p.amount_cents));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(p.recorded_by_username.c_str());
            ImGui::TableNextColumn();
            {
                const std::int64_t rev = app.payment_reversed_cents(p.id);
                char rev_buf[32];
                if (rev > 0) {
                    ImGui::PushStyleColor(ImGuiCol_Text, tok::warning);
                    right_text(money_buf(rev_buf, rev));
                    ImGui::PopStyleColor();
                } else {
                    right_text("—");
                }
            }
            ImGui::TableNextColumn();
            // Select the payment; the reason + Reverse panel is below the table.
            ImGui::BeginDisabled(!manager || app.payment_reversed_cents(p.id) >= p.amount_cents);
            if (ImGui::SmallButton(app.pay_reversal_selected_id_ == p.id ? "Selected" : "Select"))
                app.pay_reversal_selected_id_ = p.id;
            ImGui::EndDisabled();

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- Reverse a payment (reason required) ------------------------------
    section_heading("Reverse a payment");
    if (!manager) {
        perm_denied("Reversing a payment requires the Manager role.");
    } else {
        pos::db::Payment chosen;
        bool found = false;
        for (const auto& p : app.payment_rows_)
            if (p.id == app.pay_reversal_selected_id_) { chosen = p; found = true; }

        if (!found) {
            empty_state("No payment selected", "Select a payment above to reverse part or all of it.");
        } else {
            const std::int64_t rev = app.payment_reversed_cents(chosen.id);
            const std::int64_t rem = chosen.amount_cents - rev;
            char amount_buf[32], rev_buf[32];
            ImGui::Text("Payment #%lld · %s · %s",
                        static_cast<long long>(chosen.id), chosen.method.c_str(),
                        chosen.paid_at.c_str());
            ImGui::Text("Amount %s  ·  already reversed %s  ·  remaining %s",
                        money_buf(amount_buf, chosen.amount_cents),
                        money_buf(rev_buf, rev), money_buf(amount_buf, rem));

            ImGui::SetNextItemWidth(420.0f);
            ImGui::InputTextWithHint("##pay_reason", "Reason (required; shown on this page and audited)",
                                     app.pay_reason_, sizeof app.pay_reason_);
            ImGui::BeginDisabled(rem <= 0 || app.pay_reason_[0] == '\0');
            if (ImGui::Button("Reverse remaining", ImVec2(180.0f, 0.0f))) {
                app.confirm_reverse_.open(
                    "Reverse " + std::to_string(rem) + " cents of payment #" +
                        std::to_string(chosen.id) + "?",
                    "The original payment stays listed; a reversal row records who, when and why.",
                    "Reverse");
            }
            ImGui::EndDisabled();

            if (!app.pay_reversals_.empty()) {
                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                ImGui::TextUnformatted("Today's reversals:");
                ImGui::PopStyleColor();
                for (const auto& r : app.pay_reversals_) {
                    if (r.entity_type != pos::db::reversal::kPayment) continue;
                    char b[32];
                    ImGui::Text("  %s  %s  by %s  — %s",
                                r.created_at.c_str(), money_buf(b, r.amount_cents),
                                r.reversed_by_username.c_str(), r.reason.c_str());
                }
            }
        }
    }
    if (!app.pay_reversal_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.pay_reversal_message_, app.pay_reversal_error_);
    }

    draw_payment_form(app);

    if (!app.payments_message_.empty() && !app.payments_error_) {
        ImGui::Spacing();
        msg_line(app.payments_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
    EndPageBody();
}

} // namespace pos::ui
