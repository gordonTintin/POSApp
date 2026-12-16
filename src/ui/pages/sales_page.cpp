// Sales page: day's sales, completed-sales listing, line detail and manager void.
// Stage 21 (1x-theme-5): the top of this page is the searchable "Completed
// sales" listing (receipt_no, time, items count, grand total, tender, status
// dot) with a selected-sale detail panel and View receipt / Print / Reprint
// actions. It reuses the existing read-only sales_.list_sales() rows and
// sales_.sale_lines()/receipt_for_sale() paths — no new repository methods.
//
// Stage 6: date toolbar + loading/as-of, a sales table with status badges
// (VOIDED rows are dimmed and struck out — they no longer count toward
// receipts), the selected sale's line detail, and a manager-only void panel
// with an explicit permission-denied state for cashiers.
#include "ui/App.h"

#include <cctype>
#include <cstdio>
#include <ctime>
#include <string>

#include "ui/ui_common.h"

namespace pos::ui {

namespace {
// Display-only case-insensitive substring test for the completed-sales filter.
bool sales_matches(const std::string& hay, const char* needle) {
    if (!needle || !needle[0]) return true;
    std::string a = hay, b = needle;
    for (char& ch : a) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    for (char& ch : b) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return a.find(b) != std::string::npos;
}
} // namespace

void draw_sales_page(App& app) {
    using namespace ui;

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Sales & voids");
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::InputText("##sales_date", app.sales_date_, sizeof app.sales_date_,
                         ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.sales_dirty_ = true;
        app.sale_selected_ = -1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) app.sales_dirty_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Today")) {
        std::snprintf(app.sales_date_, sizeof app.sales_date_, "%s",
                      app.today_iso().c_str());
        app.sales_dirty_ = true;
        app.sale_selected_ = -1;
    }
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");

    if (app.sales_dirty_) app.refresh_sales();

    if (app.sales_error_) {
        error_state(app.sales_message_.c_str());
        return;
    }

    // ---- Completed sales listing (searchable, with status dots) ----------
    // The header search mirrors into search_buf_; the same text filters this
    // list. Every row is a read-only sale summary from sales_.list_sales().
    const std::string sales_q = trim_copy(app.search_buf_);
    const char* q = sales_q.c_str();
    auto matches_sale = [&](const pos::db::SaleSummaryRow& s) {
        if (!q[0]) return true;
        return sales_matches(s.receipt_no, q) || sales_matches(s.created_at, q) ||
               sales_matches(s.tender_type, q) || sales_matches(s.status, q);
    };
    int shown_sales = 0;
    for (const auto& s : app.sale_rows_) if (matches_sale(s)) ++shown_sales;

    if (app.sale_rows_.empty()) {
        empty_state("No sales for this date",
                    "Completed and voided sales appear here once recorded.");
    } else if (shown_sales == 0) {
        empty_state("No sales match the search",
                    "Clear the header search to see every sale for this date.");
    } else if (ImGui::BeginTable("##sales", 6, kSmartTableFlags,
                                 smart_table_height(shown_sales, false, 230.0f))) {
        ImGui::TableSetupColumn("Receipt", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Tender", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Lines", ImGuiTableColumnFlags_WidthFixed, 70.0f);
        ImGui::TableHeadersRow();

        for (std::size_t i = 0; i < app.sale_rows_.size(); ++i) {
            const auto& s = app.sale_rows_[i];
            if (!matches_sale(s)) continue;
            const bool voided = s.status != "COMPLETED";
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(s.sale_id));

            ImGui::TableNextColumn();
            if (voided) ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
            if (ImGui::Selectable(s.receipt_no.c_str(),
                                  app.sale_selected_ == static_cast<int>(i),
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowOverlap)) {
                app.sale_selected_ = static_cast<int>(i);
                app.lines_for_sale_ = -1;
            }
            if (voided) ImGui::PopStyleColor();

            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted(s.created_at.c_str());
            ImGui::PopStyleColor();

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s.tender_type.c_str());

            ImGui::TableNextColumn();
            char total_buf[32];
            if (voided) ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
            numeric_text(money_buf(total_buf, s.grand_total));
            if (voided) ImGui::PopStyleColor();

            ImGui::TableNextColumn();
            StatusDotLabel(sale_status_color(s.status), s.status.c_str(),
                           voided ? tok::text_dim : tok::text);

            ImGui::TableNextColumn();
            if (ImGui::SmallButton("View")) {
                app.sale_selected_ = static_cast<int>(i);
                app.lines_for_sale_ = -1;
            }

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    app.load_selected_sale_lines();

    const bool has_selection = app.sale_selected_ >= 0 &&
                               app.sale_selected_ < static_cast<int>(app.sale_rows_.size());

    // ---- Reprint (any sale, voided included) -----------------------------
    section_heading("Reprint");
    if (!has_selection) {
        empty_state("No sale selected", "Select a sale above to reprint its receipt.");
    } else {
        const auto& s = app.sale_rows_[app.sale_selected_];
        // One print path (view receipt text + reprint); "Print" and "Reprint"
        // are the same existing action.
        if (ImGui::Button("Print receipt")) app.print_receipt_for_sale(s.sale_id);
        if (app.sales_receipt_for_ == s.receipt_no && !app.sales_receipt_text_.empty()) {
            ImGui::Spacing();
            section_heading(s.status == "VOIDED" ? "Receipt (VOIDED)" : "Receipt");
            card_style_begin();
            ImGui::BeginChild("##sales_receipt", ImVec2(0.0f, tok::pane_receipt_h), true);
            ImGui::Indent(tok::space_md);
            ImGui::TextUnformatted(app.sales_receipt_text_.c_str());
            ImGui::Unindent(tok::space_md);
            ImGui::EndChild();
            card_style_end();
        }
    }

    if (has_selection && !app.selected_sale_lines_.empty()) {
        section_heading("Sale lines");
        if (ImGui::BeginTable("##sale_lines", 5, kTableFlags)) {
            ImGui::TableSetupColumn("SKU", ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Qty", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableSetupColumn("Unit", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("Line total", ImGuiTableColumnFlags_WidthFixed, 130.0f);
            ImGui::TableHeadersRow();
            for (const auto& l : app.selected_sale_lines_) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(l.sku.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(l.name.c_str());
                ImGui::TableNextColumn();
                numeric_text(std::to_string(l.quantity).c_str());
                ImGui::TableNextColumn();
                char unit_buf[32];
                numeric_text(money_buf(unit_buf, l.unit_price_cents));
                ImGui::TableNextColumn();
                char line_buf[32];
                numeric_text(money_buf(line_buf, l.line_total_cents));
            }
            ImGui::EndTable();
        }
    }

    // ---- Void ------------------------------------------------------------
    section_heading("Void a completed sale");
    const bool manager = app.is_manager();
    if (!manager) {
        perm_denied("Voids require the Manager role.");
    } else {
        const bool selected_completed =
            has_selection && app.sale_rows_[app.sale_selected_].status == "COMPLETED";

        if (!has_selection) {
            empty_state("No sale selected", "Select a COMPLETED sale above to void it.");
        } else if (!selected_completed) {
            empty_state("Selected sale is already voided",
                        "Only COMPLETED sales can be voided.");
        } else {
            ImGui::SetNextItemWidth(420.0f);
            ImGui::InputTextWithHint("##void_reason", "Reason (required for the audit trail)",
                                     app.void_reason_, sizeof app.void_reason_);

            ImGui::BeginDisabled(app.void_reason_[0] == '\0');
            ImGui::PushStyleColor(ImGuiCol_Button, tok::error);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, tok::accent_hi);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, tok::accent);
            if (ImGui::Button("Void selected sale", ImVec2(190.0f, 0.0f))) {
                const auto& s = app.sale_rows_[app.sale_selected_];
                app.confirm_void_.open("Void " + s.receipt_no + "?",
                                       "Stock is restored and the sale's payment rows are "
                                       "reversed. This cannot be undone.",
                                       "Void sale");
            }
            ImGui::PopStyleColor(3);
            ImGui::EndDisabled();
        }
    }

    if (!app.sales_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.sales_message_, app.sales_error_);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
