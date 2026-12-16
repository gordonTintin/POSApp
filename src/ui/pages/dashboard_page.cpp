// Dashboard page: light SaaS analytics overview.
//
// Stage 21 (1x-theme-4): hero KPI row with delta badges vs the prior day,
// a 14-day sales analysis graph (vertical bars drawn with the ImGui draw
// list), tender mix bars, best sales days, low stock, top sellers and a
// recent-sales list with status dots. Every number comes from existing
// ReportsRepository / SalesRepository outputs loaded read-only in
// App::refresh_dashboard(); this file only formats and lays out. All money is
// formatted through the existing money_buf() formatter — no *_cents math here.
#include "ui/App.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "ui/ui_common.h"

namespace pos::ui {
namespace {

// Signed percent change between `now` and `prior` for a delta badge, using
// integer display maths on already-formatted cents (zero prior = no baseline).
// Returns "" when there is no meaningful baseline.
std::string delta_pct(std::int64_t now, std::int64_t prior, bool& up, bool& passive) {
    if (prior == 0 && now == 0) { passive = true; up = true; return "0%"; }
    if (prior == 0) { passive = true; up = true; return "new"; }
    const std::int64_t diff = now - prior;
    // abs(diff) * 100 / abs(prior); display only, never stored.
    const std::int64_t ad = diff < 0 ? -diff : diff;
    const std::int64_t ap = prior < 0 ? -prior : prior;
    const long long pct = static_cast<long long>((ad * 100 + ap / 2) / ap);
    up = diff >= 0;
    passive = (diff == 0);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld%%", pct);
    return buf;
}

using namespace ui;

void hero_card(bool has_delta, const char* label, const char* value, ImVec4 accent,
               std::int64_t now, std::int64_t prior, bool delta_is_count,
               const char* sub) {
    BeginCard("##hero");
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    {
        ScopedFont f(heading_font());
        ImGui::PushStyleColor(ImGuiCol_Text, accent);
        ImGui::TextUnformatted(value);
        ImGui::PopStyleColor();
    }
    if (has_delta) {
        ImGui::Spacing();
        if (delta_is_count) {
            const long long d = static_cast<long long>(now - prior);
            char buf[32];
            if (d == 0) std::snprintf(buf, sizeof buf, "0");
            else std::snprintf(buf, sizeof buf, "%lld", d < 0 ? -d : d);
            DeltaBadge(buf, d >= 0, d == 0);
        } else {
            bool up = true, passive = false;
            const std::string pct = delta_pct(now, prior, up, passive);
            DeltaBadge(pct.c_str(), up, passive);
        }
    }
    if (sub && sub[0]) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
        ImGui::TextUnformatted(sub);
        ImGui::PopStyleColor();
    }
    EndCard();
}

// Date label for the day index i in a 14-day window ending on `dash_date`.
std::string window_day(const std::string& last_day, int days_back) {
    // Display label only ("MM-DD"); reuse the calendar shift logic by asking
    // the date itself: last_day - days_back.
    int y = 0, m = 0, d = 0;
    if (std::sscanf(last_day.c_str(), "%d-%d-%d", &y, &m, &d) != 3) return last_day;
    std::tm t{};
    t.tm_year = y - 1900;
    t.tm_mon  = m - 1;
    t.tm_mday = d - days_back;
    const std::time_t tt = _mkgmtime(&t);
    std::tm out{};
#ifdef _WIN32
    gmtime_s(&out, &tt);
#else
    gmtime_r(&tt, &out);
#endif
    char buf[16];
    std::strftime(buf, sizeof buf, "%m-%d", &out);
    return buf;
}

} // namespace

void draw_dashboard_page(App& app) {
    using namespace ui;

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Daily overview");
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::InputText("##dash_date", app.dash_date_, sizeof app.dash_date_,
                         ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.dash_dirty_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) app.dash_dirty_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Today")) {
        std::snprintf(app.dash_date_, sizeof app.dash_date_, "%s",
                      app.today_iso().c_str());
        app.dash_dirty_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Yesterday")) {
        // Stage 20: yesterday in the business timezone, through the one boundary.
        std::snprintf(app.dash_date_, sizeof app.dash_date_, "%s",
                      app.business_date_offset(-1).c_str());
        app.dash_dirty_ = true;
    }
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");

    if (app.dash_dirty_) app.refresh_dashboard();

    if (app.dash_error_) {
        error_state(app.dash_message_.c_str());
        return;   // don't paint stale metrics as if they were current
    }

    char amt[32];
    char sub[64];

    // ---- Hero KPI row with delta badges (vs the prior day) -----------------
    const bool has_sales_today = app.dash_summary_.transaction_count > 0 ||
                                 !app.dash_tenders_.empty();
    const bool dy = app.dash_has_yest_;
    if (ImGui::BeginTable("##hero_row", 4, ImGuiTableFlags_SizingStretchProp)) {
        for (int i = 0; i < 4; ++i)
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();

        ImGui::TableNextColumn();
        hero_card(dy, "Gross sales",
                  money_buf(amt, app.dash_summary_.gross_sales_cents), tok::accent,
                  app.dash_summary_.gross_sales_cents, app.dash_yesterday_.gross_sales_cents,
                  false, "subtotal - discount + tax");

        ImGui::TableNextColumn();
        hero_card(dy, "Transactions",
                  std::to_string(app.dash_summary_.transaction_count).c_str(), tok::text,
                  app.dash_summary_.transaction_count, app.dash_yesterday_.transaction_count,
                  true, "completed sales");

        ImGui::TableNextColumn();
        // No prior-day receipts are loaded (single-day receipts only), so no
        // delta badge on this card to avoid a misleading baseline.
        hero_card(false, "Net receipts",
                  money_buf(amt, app.dash_receipts_.net_cents), tok::success,
                  0, 0, false, "gross - reversals");

        ImGui::TableNextColumn();
        hero_card(dy, "Avg basket",
                  money_buf(amt, app.dash_summary_.avg_basket_cents), tok::text_dim,
                  app.dash_summary_.avg_basket_cents, app.dash_yesterday_.avg_basket_cents,
                  false, "per completed sale");

        ImGui::EndTable();
    }

    // Stage 25-2: the hero KPI strip above stays pinned; the remaining blocks
    // (empty state / graph / tender mix + best days / recent sales / breakdown
    // tables) live in a bounded child that scrolls internally when the
    // effective viewport is 720p/1080p. The page chrome never scrolls.
    ImGui::Spacing();
    ImGui::BeginChild("##dash_grid", ImGui::GetContentRegionAvail(),
                      ImGuiChildFlags_None, 0);   // a child scrolls vertically by default

    // Empty state: a day with no sales at all shows zero metrics + "no sales yet".
    if (!has_sales_today) {
        empty_state("No sales yet",
                    "Completed sales for this date will appear here once rung.");
    }

    // ---- Sales analysis graph (last 14 business days) ----------------------
    ImGui::Spacing();
    BeginCard("##sales_graph_card");
    {
        ScopedFont hf(heading_font());
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text);
        ImGui::TextUnformatted("Sales analysis");
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    std::snprintf(sub, sizeof sub, "Daily gross sales, last %d days to %s",
                  static_cast<int>(app.dash_window_.size()), app.dash_date_);
    ImGui::TextUnformatted(sub);
    ImGui::PopStyleColor();
    ImGui::Spacing();

    const int n = static_cast<int>(app.dash_window_.size());
    std::int64_t max_day = 0, sum_window = 0, sum_txns = 0;
    for (const auto& d : app.dash_window_) {
        max_day = std::max(max_day, d.gross_sales_cents);
        sum_window += d.gross_sales_cents;
        sum_txns += d.transaction_count;
    }
    if (n == 0 || sum_window == 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("no sales yet");
        ImGui::PopStyleColor();
    } else {
        // Chart geometry: 180px tall plot; bars equally spaced across the card.
        const float plot_h = 160.0f;
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float slot = avail_w / static_cast<float>(n);
        const float bar_w = std::max(6.0f, slot * 0.55f);
        const ImVec2 base = ImGui::GetCursorScreenPos();
        const float base_y = base.y + plot_h;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        // Baseline + horizontal grid lines (tokens for color).
        dl->AddLine(ImVec2(base.x, base_y), ImVec2(base.x + avail_w, base_y),
                    ImColor(tok::border), 1.0f);
        for (int g = 1; g <= 3; ++g) {
            const float gy = base_y - plot_h * (static_cast<float>(g) / 4.0f);
            dl->AddLine(ImVec2(base.x, gy), ImVec2(base.x + avail_w, gy),
                        ImColor(tok::divisor), 1.0f);
        }
        int hovered = -1;
        for (int i = 0; i < n; ++i) {
            const auto& d = app.dash_window_[static_cast<std::size_t>(i)];
            const float frac = max_day > 0
                                   ? static_cast<float>(d.gross_sales_cents) /
                                         static_cast<float>(max_day)
                                   : 0.0f;
            const float bh = plot_h * (frac > 0.02f ? frac : (d.gross_sales_cents > 0 ? 0.02f : 0.0f));
            const float x0 = base.x + slot * static_cast<float>(i) + (slot - bar_w) * 0.5f;
            const bool is_today = (i == n - 1);
            if (d.gross_sales_cents > 0) {
                dl->AddRectFilled(ImVec2(x0, base_y - bh), ImVec2(x0 + bar_w, base_y),
                                  ImColor(is_today ? tok::accent : tok::accent_bg),
                                  tok::round_xs);
                if (is_today) dl->AddRect(ImVec2(x0, base_y - bh), ImVec2(x0 + bar_w, base_y),
                                          ImColor(tok::accent), tok::round_xs, 0, 1.0f);
            }
            // Invisible hover target over the whole slot column.
            ImGui::SetCursorScreenPos(ImVec2(base.x + slot * static_cast<float>(i), base.y));
            ImGui::PushID(i);
            ImGui::InvisibleButton("##bar", ImVec2(slot, plot_h));
            if (ImGui::IsItemHovered()) hovered = i;
            ImGui::PopID();
        }
        // X labels: first, middle and last day only (avoids clipping at 1280px).
        ImGui::SetCursorScreenPos(ImVec2(base.x, base_y + tok::space_xs));
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
        for (int i = 0; i < n; ++i) {
            if (i != 0 && i != n / 2 && i != n - 1) continue;
            const std::string lbl = window_day(app.dash_date_, n - 1 - i);
            const float tw = ImGui::CalcTextSize(lbl.c_str()).x;
            float lx = base.x + slot * static_cast<float>(i) + (slot - tw) * 0.5f;
            if (i == 0) lx = base.x;
            if (i == n - 1) lx = base.x + avail_w - tw;
            ImGui::SetCursorScreenPos(ImVec2(lx, base_y + tok::space_xs));
            ImGui::TextUnformatted(lbl.c_str());
        }
        ImGui::PopStyleColor();
        ImGui::SetCursorScreenPos(ImVec2(base.x, base_y + ImGui::GetTextLineHeight() + tok::space_md));

        // Hover tooltip: date, gross, transactions, and the day-over-day delta.
        if (hovered >= 0 && hovered < n) {
            const auto& d = app.dash_window_[static_cast<std::size_t>(hovered)];
            const auto& prev = hovered > 0
                                   ? app.dash_window_[static_cast<std::size_t>(hovered - 1)]
                                   : app.dash_prior_;
            char gross[32];
            money_buf(gross, d.gross_sales_cents);
            bool up = true, passive = false;
            const bool same_day_prev = (prev.transaction_count > 0 || prev.gross_sales_cents > 0);
            const std::string pct = same_day_prev
                                        ? delta_pct(d.gross_sales_cents, prev.gross_sales_cents,
                                                    up, passive)
                                        : std::string("no prior sales");
            // Full date label: YYYY-MM-DD of this window slot.
            const std::string md = window_day(app.dash_date_, n - 1 - hovered);
            const std::string today = app.dash_date_;
            const std::string full = today.size() >= 4 ? today.substr(0, 4) + "-" + md : md;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(tok::space_lg, tok::space_md));
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(full.c_str());
            ImGui::Separator();
            ImGui::Text("Gross: %s", gross);
            ImGui::Text("Transactions: %lld", static_cast<long long>(d.transaction_count));
            if (same_day_prev)
                ImGui::Text("vs prev day: %s%s", up ? "+" : "-", pct.c_str());
            else
                ImGui::TextUnformatted("vs prev day: no prior sales");
            ImGui::EndTooltip();
            ImGui::PopStyleVar();
        }
    }
    // Window summary strip.
    {
        char wbuf[32];
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::Text("Window total %s  ·  %lld sales  ·  net receipts %s",
                    money_buf(wbuf, sum_window),
                    static_cast<long long>(sum_txns),
                    money_buf(wbuf, app.dash_window_receipts_.net_cents));
        ImGui::PopStyleColor();
    }
    EndCard();

    // ---- Tender mix + Best days ---------------------------------------------
    if (ImGui::BeginTable("##dash_two_col", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("##mix", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("##best", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextRow();

        // Tender mix (window, not just today).
        ImGui::TableNextColumn();
        BeginCard("##tender_mix");
        {
            ScopedFont hf(heading_font());
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text);
            ImGui::TextUnformatted("Tender mix");
            ImGui::PopStyleColor();
        }
        if (app.dash_window_tenders_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted("No completed sales in this window");
            ImGui::PopStyleColor();
        } else {
            std::int64_t total = 0;
            for (const auto& t : app.dash_window_tenders_) total += t.total_cents;
            const ImVec4 fills[] = {tok::accent, tok::success, tok::warning, tok::neutral};
            int k = 0;
            for (const auto& t : app.dash_window_tenders_) {
                char v[32];
                money_buf(v, t.total_cents);
                const float frac = total > 0
                                       ? static_cast<float>(t.total_cents) / static_cast<float>(total)
                                       : 0.0f;
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text);
                ImGui::TextUnformatted(t.tender_type.c_str());
                ImGui::PopStyleColor();
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                ImGui::Text("%s  (%lld)", v, static_cast<long long>(t.count));
                ImGui::PopStyleColor();
                char pl[16];
                std::snprintf(pl, sizeof pl, "%d%%", static_cast<int>(frac * 100.0f + 0.5f));
                ProgressBarCompact(frac, fills[k % 4], pl);
                ImGui::Spacing();
                ++k;
            }
        }
        EndCard();

        // Best days in the window: ranked table (day | gross | txn | avg
        // basket | share bar). Reuses the 14-day window already fetched; no
        // new query, no new math — only formatting and a proportional bar.
        ImGui::TableNextColumn();
        BeginCard("##best_days");
        {
            ScopedFont hf(heading_font());
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text);
            ImGui::TextUnformatted("Best days");
            ImGui::PopStyleColor();
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        std::snprintf(sub, sizeof sub, "(last %d days)", n);
        ImGui::TextUnformatted(sub);
        ImGui::PopStyleColor();
        ImGui::Spacing();
        // Collect days with sales, rank by gross desc, show top 5.
        std::vector<int> ranked;
        for (int i = 0; i < n; ++i)
            if (app.dash_window_[static_cast<std::size_t>(i)].transaction_count > 0)
                ranked.push_back(i);
        std::sort(ranked.begin(), ranked.end(), [&](int a, int b) {
            return app.dash_window_[static_cast<std::size_t>(a)].gross_sales_cents >
                   app.dash_window_[static_cast<std::size_t>(b)].gross_sales_cents;
        });
        if (ranked.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted("no sales yet");
            ImGui::PopStyleColor();
        } else {
            if (static_cast<int>(ranked.size()) > 5) ranked.resize(5);
            const std::int64_t top = app.dash_window_[static_cast<std::size_t>(ranked.front())]
                                         .gross_sales_cents;
            if (ImGui::BeginTable("##best_tbl", 5, kTableFlags)) {
                ImGui::TableSetupColumn("Day", ImGuiTableColumnFlags_WidthFixed, 58.0f);
                ImGui::TableSetupColumn("Gross", ImGuiTableColumnFlags_WidthFixed, 78.0f);
                ImGui::TableSetupColumn("Txn", ImGuiTableColumnFlags_WidthFixed, 40.0f);
                ImGui::TableSetupColumn("Avg", ImGuiTableColumnFlags_WidthFixed, 78.0f);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();
                for (int idx : ranked) {
                    const auto& d = app.dash_window_[static_cast<std::size_t>(idx)];
                    char v[32], avg[32];
                    money_buf(v, d.gross_sales_cents);
                    money_buf(avg, d.avg_basket_cents);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(window_day(app.dash_date_, n - 1 - idx).c_str());
                    ImGui::TableNextColumn();
                    numeric_text(v);
                    ImGui::TableNextColumn();
                    numeric_text(std::to_string(d.transaction_count).c_str());
                    ImGui::TableNextColumn();
                    numeric_text(avg);
                    ImGui::TableNextColumn();
                    // Subtle per-row bar (cell width minus padding).
                    const float cell_w = ImGui::GetContentRegionAvail().x;
                    const float frac = top > 0
                                           ? static_cast<float>(d.gross_sales_cents) /
                                                 static_cast<float>(top)
                                           : 0.0f;
                    if (cell_w > 4.0f) {
                        const float y = ImGui::GetCursorPosY() +
                                        (ImGui::GetTextLineHeight() -
                                         tok::compact_bar_height) * 0.5f;
                        ImGui::SetCursorPosY(y);
                        ProgressBarCompact(frac, idx == ranked.front() ? tok::accent : tok::accent_hi,
                                           nullptr, cell_w);
                    }
                }
                ImGui::EndTable();
            }
        }
        EndCard();

        ImGui::EndTable();
    }

    // ---- Recent sales (status dots) -----------------------------------------
    ImGui::Spacing();
    BeginCard("##recent_sales");
    {
        ScopedFont hf(heading_font());
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text);
        ImGui::TextUnformatted("Recent sales");
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    std::snprintf(sub, sizeof sub, "for %s", app.dash_date_);
    ImGui::TextUnformatted(sub);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    if (app.dash_recent_sales_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("no sales yet");
        ImGui::PopStyleColor();
    } else if (ImGui::BeginTable("##recent_tbl", 5, kTableFlags)) {
        ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Receipt", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Tender", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableHeadersRow();
        for (const auto& s : app.dash_recent_sales_) {
            // created_at is "YYYY-MM-DDTHH:MM:SSZ"; show the time part.
            std::string when = s.created_at;
            const auto tpos = when.find('T');
            if (tpos != std::string::npos && when.size() >= tpos + 9) {
                when = when.substr(tpos + 1, 8) + " UTC";
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(when.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s.receipt_no.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s.tender_type.c_str());
            ImGui::TableNextColumn();
            StatusDotLabel(sale_status_color(s.status), s.status.c_str(), tok::text);
            ImGui::TableNextColumn();
            numeric_text(money_buf(amt, s.grand_total));
        }
        ImGui::EndTable();
    }
    EndCard();

    // ---- Tender breakdown (today) ------------------------------------------
    section_heading("Tender breakdown");
    if (app.dash_tenders_.empty()) {
        empty_state("No completed sales for this date");
    } else if (ImGui::BeginTable("##tenders", 3, kTableFlags)) {
        ImGui::TableSetupColumn("Tender", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, 160.0f);
        ImGui::TableHeadersRow();
        for (const auto& t : app.dash_tenders_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(t.tender_type.c_str());
            ImGui::TableNextColumn();
            numeric_text(std::to_string(t.count).c_str());
            ImGui::TableNextColumn();
            numeric_text(money_buf(amt, t.total_cents));
        }
        ImGui::EndTable();
    }

    // ---- Low stock ---------------------------------------------------------
    section_heading("Low stock");
    if (app.dash_low_stock_.empty()) {
        empty_state("All products above reorder level");
    } else if (ImGui::BeginTable("##low", 4, kTableFlags)) {
        ImGui::TableSetupColumn("SKU", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("On hand", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Reorder", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableHeadersRow();
        for (const auto& i : app.dash_low_stock_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(i.sku.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(i.name.c_str());
            ImGui::TableNextColumn();
            numeric_text(std::to_string(i.quantity_on_hand).c_str());
            ImGui::TableNextColumn();
            numeric_text(std::to_string(i.reorder_level).c_str());
        }
        ImGui::EndTable();
    }

    // ---- Top sellers -------------------------------------------------------
    section_heading("Top sellers");
    if (app.dash_top_items_.empty()) {
        empty_state("No item sales for this date");
    } else if (ImGui::BeginTable("##top", 4, kTableFlags)) {
        ImGui::TableSetupColumn("SKU", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Units", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Revenue", ImGuiTableColumnFlags_WidthFixed, 160.0f);
        ImGui::TableHeadersRow();
        for (const auto& i : app.dash_top_items_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(i.sku.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(i.name.c_str());
            ImGui::TableNextColumn();
            numeric_text(std::to_string(i.units).c_str());
            ImGui::TableNextColumn();
            numeric_text(money_buf(amt, i.revenue));
        }
        ImGui::EndTable();
    }

    // ---- Footer -----------------------------------------------------------
    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
    ImGui::EndChild();   // ##dash_grid
}

} // namespace pos::ui
