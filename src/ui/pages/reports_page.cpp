// Reports page: day profitability, tender mix, low stock value and CSV export.
//
// Stage 12. All numbers come from ReportsRepository read-only queries; the
// export writes a file next to the configured csv_export_path directory and
// never touches the ledger.
#include "ui/App.h"

#include <cstdio>
#include <string>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_reports_page(App& app) {
    using namespace ui;
    BeginPageBody("##page_body");
    using namespace ui;

    if (app.reports_dirty_) app.refresh_reports();

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Reports");
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::InputText("##rep_date", app.rep_date_, sizeof app.rep_date_,
                         ImGuiInputTextFlags_EnterReturnsTrue))
        app.reports_dirty_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Refresh##rep")) app.reports_dirty_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Today##rep")) {
        std::snprintf(app.rep_date_, sizeof app.rep_date_, "%s", app.today_iso().c_str());
        if (!app.rep_range_on_ || app.rep_from_[0] == '\0') {
            std::snprintf(app.rep_from_, sizeof app.rep_from_, "%s", app.rep_date_);
            std::snprintf(app.rep_to_, sizeof app.rep_to_, "%s", app.rep_date_);
        }
        app.reports_dirty_ = true;
    }
    ImGui::SameLine();
    // 19c-1: range mode is opt-in; the single-date control above stays the
    // default so the Dashboard/CSV paths and the counter checklist are unchanged.
    if (ImGui::Checkbox("Range##rep", &app.rep_range_on_)) app.reports_dirty_ = true;
    if (app.rep_range_on_) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        if (ImGui::InputText("##rep_from", app.rep_from_, sizeof app.rep_from_,
                             ImGuiInputTextFlags_EnterReturnsTrue))
            app.reports_dirty_ = true;
        ImGui::SameLine();
        ImGui::TextUnformatted("to");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        if (ImGui::InputText("##rep_to", app.rep_to_, sizeof app.rep_to_,
                             ImGuiInputTextFlags_EnterReturnsTrue))
            app.reports_dirty_ = true;
    }
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");

    if (app.reports_error_) {
        error_state(app.reports_message_.c_str());
        return;
    }

    // ---- KPI cards -------------------------------------------------------
    char amt[32], sub[64];
    if (ImGui::BeginTable("##rep_metrics", 4, kTableFlags)) {
        for (int i = 0; i < 4; ++i)
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();

        ImGui::TableNextColumn();
        std::snprintf(sub, sizeof sub, "%lld sale(s)", static_cast<long long>(app.rep_summary_.transaction_count));
        metric_card("Revenue (net of tax)", money_buf(amt, app.rep_profit_.revenue_net_cents), sub, tok::info);

        ImGui::TableNextColumn();
        std::snprintf(sub, sizeof sub, "COGS %s", money_buf(amt, app.rep_profit_.cost_cents));
        metric_card("Gross profit", money_buf(amt, app.rep_profit_.gross_profit_cents), sub, tok::success);

        ImGui::TableNextColumn();
        std::snprintf(sub, sizeof sub, "expenses %s", money_buf(amt, app.rep_expenses_cents_));
        metric_card("Net after expenses", money_buf(amt, app.rep_net_after_expenses_), sub, tok::warning);

        ImGui::TableNextColumn();
        std::snprintf(sub, sizeof sub, "%lld units", static_cast<long long>(app.rep_valuation_.units));
        metric_card("Stock at cost", money_buf(amt, app.rep_valuation_.cost_cents), sub, tok::accent);

        ImGui::EndTable();
    }

    // ---- Two-column detail layout (Stage 24-4) ----------------------------
    // Left: Cash view + Tender breakdown. Right: By cashier + Export (export
    // pinned at the top of the right column so it is always visible without
    // page scroll). Each table sizes to its content and never scrolls.
    if (ImGui::BeginTable("##rep_cols", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("##rep_left", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("##rep_right", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextRow();

        ImGui::TableNextColumn();
        // ---- Net receipts vs gross sales ---------------------------------
        section_heading("Cash view");
        if (ImGui::BeginTable("##rep_cash", 2, kTableFlags)) {
            ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 140.0f);
            ImGui::TableHeadersRow();
            auto row = [](const char* label, std::int64_t cents) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(label);
                ImGui::TableNextColumn();
                char buf[32];
                right_text(money_buf(buf, cents));
            };
            row("Gross sales (incl. tax)", app.rep_summary_.gross_sales_cents);
            row("Tax collected", app.rep_summary_.tax_cents);
            row("Net receipts (payments ledger)", app.rep_receipts_.net_cents);
            row("Standalone receipts", app.rep_receipts_.standalone_cents);
            row("Expenses", app.rep_expenses_cents_);
            ImGui::EndTable();
        }

        // ---- Tender breakdown --------------------------------------------
        section_heading("Tender breakdown");
        if (app.rep_tenders_.empty()) {
            empty_state("No completed sales for this date");
        } else if (ImGui::BeginTable("##rep_tenders", 3, kTableFlags)) {
            ImGui::TableSetupColumn("Tender", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 70.0f);
            ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableHeadersRow();
            for (const auto& t : app.rep_tenders_) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(t.tender_type.c_str());
                ImGui::TableNextColumn(); right_text(std::to_string(t.count).c_str());
                ImGui::TableNextColumn(); right_text(money_buf(amt, t.total_cents));
            }
            ImGui::EndTable();
        }

        ImGui::TableNextColumn();
        // ---- Export (pinned at the top of the right column) --------------
        section_heading("Export");
        ImGui::SetNextItemWidth(260.0f);
        ImGui::InputTextWithHint("##rep_csv", "path for the CSV file",
                                 app.rep_csv_path_, sizeof app.rep_csv_path_);
        ImGui::SameLine();
        if (ImGui::Button("Export CSV")) app.export_reports_csv();
        app.last_export_rect_max_ = ImGui::GetItemRectMax();

        // ---- Per cashier (19c-2) -----------------------------------------
        // Attribution is by sales.created_at (when the sale was rung), so a void
        // later never moves a sale to another day. Only cashiers with sales in the
        // range appear.
        section_heading("By cashier");
        if (app.rep_cashiers_.empty()) {
            empty_state("No completed sales in this range");
        } else if (ImGui::BeginTable("##rep_cashiers", 5, kTableFlags)) {
            ImGui::TableSetupColumn("Cashier", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Sales", ImGuiTableColumnFlags_WidthFixed, 60.0f);
            ImGui::TableSetupColumn("Gross", ImGuiTableColumnFlags_WidthFixed, 100.0f);
            ImGui::TableSetupColumn("Reversals", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableSetupColumn("Net", ImGuiTableColumnFlags_WidthFixed, 100.0f);
            ImGui::TableHeadersRow();
            char b[32];
            std::int64_t sum_net = 0;
            for (const auto& c : app.rep_cashiers_) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(c.cashier_username.c_str());
                ImGui::TableNextColumn(); right_text(std::to_string(c.transaction_count).c_str());
                ImGui::TableNextColumn(); right_text(money_buf(b, c.gross_cents));
                ImGui::TableNextColumn(); right_text(money_buf(b, c.reversal_cents));
                ImGui::TableNextColumn(); right_text(money_buf(b, c.net_cents));
                sum_net += c.net_cents;
            }
            // The total row equals net receipts for the same range by construction.
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted("Total");
            ImGui::TableNextColumn(); ImGui::TextUnformatted("");
            ImGui::TableNextColumn(); ImGui::TextUnformatted("");
            ImGui::TableNextColumn(); ImGui::TextUnformatted("");
            ImGui::TableNextColumn(); right_text(money_buf(b, sum_net));
            ImGui::EndTable();
        }

        ImGui::EndTable();   // rep_cols
    }

    if (!app.reports_message_.empty() && !app.reports_error_) {
        ImGui::Spacing();
        msg_line(app.reports_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
    EndPageBody();
}

} // namespace pos::ui
