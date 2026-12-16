// Inventory page: electrical stock list, filters, product editor entry points
// and manager stock adjustments.
//
// Stage 6: a toolbar (refresh + filters + manager-only "New product"), a stock
// table with LOW/below-zero highlighting and a clear "no matches" state, and a
// stock-adjustment panel (manager-only, with an explicit permission-denied
// state for cashiers). Category/supplier management lives on its own pages.
// All writes stay in the App actions and repositories.
#include "ui/App.h"

#include <cctype>
#include <string>

#include <cstdio>
#include <string>
#include <vector>

#include "ui/ui_common.h"

namespace pos::ui {
namespace {

const char* const kAdjustReasons[] = {"RESTOCK", "DAMAGE", "COUNT_CORRECTION", "RETURN"};

// "13A socket  230V / 13A  Schneider" — only the parts that are set.
std::string spec_line(const pos::db::ProductStock& row) {
    std::string out;
    if (!row.brand.empty()) out += row.brand + "  ";
    if (!row.nominal_voltage.empty()) out += row.nominal_voltage;
    if (!row.current_or_wattage.empty()) {
        if (!out.empty() && out.back() != ' ') out += " ";
        out += "/ " + row.current_or_wattage;
    }
    return out;
}

} // namespace

void draw_inventory_page(App& app) {
    using namespace ui;

    if (app.stock_dirty_) app.refresh_stock();
    if (app.lookup_dirty_) app.refresh_catalog_lookups();

    const bool manager = app.is_manager();

    // ---- Toolbar ---------------------------------------------------------
    section_heading("Inventory");
    if (ImGui::Button("Refresh")) {
        app.stock_dirty_ = true;
        app.lookup_dirty_ = true;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Show inactive", &app.show_inactive_);
    ImGui::SameLine();
    loading_indicator(app.is_refreshing(), "Refreshing…");
    ImGui::SameLine();

    // Category / supplier filters (slot 0 = all).
    std::vector<std::string> cat_names{"All categories"};
    cat_names.reserve(app.categories_.size() + 1);
    for (const auto& c : app.categories_)
        cat_names.push_back(c.is_active ? c.name : c.name + " (inactive)");
    std::vector<const char*> cat_ptrs;
    for (const auto& n : cat_names) cat_ptrs.push_back(n.c_str());
    ImGui::SetNextItemWidth(200.0f);
    ImGui::Combo("Category##invfilter", &app.category_filter_, cat_ptrs.data(),
                 static_cast<int>(cat_ptrs.size()));
    ImGui::SameLine();

    std::vector<std::string> sup_names{"All suppliers"};
    sup_names.reserve(app.suppliers_.size() + 1);
    for (const auto& s : app.suppliers_)
        sup_names.push_back(s.is_active ? s.name : s.name + " (inactive)");
    std::vector<const char*> sup_ptrs;
    for (const auto& n : sup_names) sup_ptrs.push_back(n.c_str());
    ImGui::SetNextItemWidth(200.0f);
    ImGui::Combo("Supplier##invfilter", &app.supplier_filter_, sup_ptrs.data(),
                 static_cast<int>(sup_ptrs.size()));
    ImGui::SameLine();

    ImGui::BeginDisabled(!manager);
    if (ImGui::Button("New product")) app.open_create_product();
    ImGui::EndDisabled();
    if (!manager) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Manager role required to add or edit products.");
        ImGui::PopStyleColor();
    }

    // ---- Stock table -----------------------------------------------------
    const std::int64_t cat_filter = app.category_filter_ == 0
                                        ? 0
                                        : app.categories_[app.category_filter_ - 1].id;
    const std::int64_t sup_filter = app.supplier_filter_ == 0
                                        ? 0
                                        : app.suppliers_[app.supplier_filter_ - 1].id;

    // Stage 21 theme-2: the header search mirrors into search_buf_; apply it as
    // a display filter here (same buffer the in-page search field edits).
    const std::string inv_q = ui::trim_copy(app.search_buf_);
    const char* q = inv_q.c_str();
    auto contains_ci = [](const std::string& hay, const char* needle) {
        if (!needle || !needle[0]) return true;
        std::string a = hay, b = needle;
        for (char& ch : a) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        for (char& ch : b) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return a.find(b) != std::string::npos;
    };

    int shown = 0;
    for (const auto& row : app.stock_rows_) {
        if (!app.show_inactive_ && !row.product.is_active) continue;
        if (cat_filter > 0 && row.category_id != cat_filter) continue;
        if (sup_filter > 0 && row.supplier_id != sup_filter) continue;
        if (!contains_ci(row.product.name, q) && !contains_ci(row.product.sku, q) &&
            !contains_ci(row.product.barcode, q))
            continue;
        ++shown;
    }

    if (shown == 0) {
        if (app.inventory_error_) {
            error_state(app.inventory_message_.c_str());
        } else {
            empty_state("No products match the current filters",
                        "Adjust the search, category/supplier filters or show inactive products.");
        }
    } else if (ImGui::BeginTable("##stock", 8, kSmartTableFlags,
                                 smart_table_height(static_cast<int>(shown), false, 190.0f))) {
        // Stage 24-3: reserve 190px below the table for the Stock adjustment
        // panel (selected product line + one row of fields + Apply button) so
        // the adjustment controls and "New product" are visible without page scroll.
        // Stage 21 (1x-theme-6): compact fixed widths so the action column
        // (Label + Edit + Deactivate/Activate) is fully visible without
        // horizontal scrolling at 1280x800; name/spec share the rest.
        ImGui::TableSetupColumn("SKU", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.8f);
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed, 106.0f);
        ImGui::TableSetupColumn("Spec", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("Unit", ImGuiTableColumnFlags_WidthFixed, 52.0f);
        ImGui::TableSetupColumn("Price", ImGuiTableColumnFlags_WidthFixed, 88.0f);
        ImGui::TableSetupColumn("Stock", ImGuiTableColumnFlags_WidthFixed, 136.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 186.0f);
        ImGui::TableHeadersRow();

        for (std::size_t i = 0; i < app.stock_rows_.size(); ++i) {
            const auto& row = app.stock_rows_[i];
            if (!app.show_inactive_ && !row.product.is_active) continue;
            if (cat_filter > 0 && row.category_id != cat_filter) continue;
            if (sup_filter > 0 && row.supplier_id != sup_filter) continue;
            if (!contains_ci(row.product.name, q) && !contains_ci(row.product.sku, q) &&
                !contains_ci(row.product.barcode, q))
                continue;

            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(row.product.id));

            ImGui::TableNextColumn();
            if (ImGui::Selectable(row.product.sku.c_str(),
                                  app.inventory_selected_ == static_cast<int>(i),
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowOverlap)) {
                app.inventory_selected_ = static_cast<int>(i);
            }

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.product.name.c_str());
            if (!row.product.is_active) {
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                ImGui::TextUnformatted("(inactive)");
                ImGui::PopStyleColor();
            } else if (row.quantity_on_hand <= row.product.reorder_level) {
                ImGui::SameLine();
                state_badge("LOW", tok::warning);
            }

            ImGui::TableNextColumn();
            // Stage 21 (1x-theme-6): readable placeholders instead of "—" /
            // "no supplier"; the underlying data is unchanged (no auto-create).
            if (row.category_name.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
                ImGui::TextUnformatted("Uncategorized");
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("No category assigned to this product");
            } else {
                ImGui::TextUnformatted(row.category_name.c_str());
            }
            ImGui::TableNextColumn();
            const std::string spec = spec_line(row);
            if (spec.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
                ImGui::TextUnformatted("No specs");
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("No voltage, wattage or brand recorded");
            } else {
                ImGui::TextUnformatted(spec.c_str());
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.unit_type.c_str());
            ImGui::TableNextColumn();
            char price_buf[32];
            numeric_text(money_buf(price_buf, row.product.selling_price_cents));
            ImGui::TableNextColumn();
            // On hand vs reorder, unambiguous: "On hand: 1 · Reorder: 1".
            const bool low = row.quantity_on_hand <= row.product.reorder_level;
            const bool out = row.quantity_on_hand <= 0;
            if (out) ImGui::PushStyleColor(ImGuiCol_Text, tok::error);
            else if (low) ImGui::PushStyleColor(ImGuiCol_Text, tok::warning);
            char stock_buf[48];
            std::snprintf(stock_buf, sizeof stock_buf, "On hand: %lld \xC2\xB7 Reorder: %lld",
                          static_cast<long long>(row.quantity_on_hand),
                          static_cast<long long>(row.product.reorder_level));
            right_text(stock_buf);
            if (out || low) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("On hand = units currently in stock; Reorder = alert "
                                  "threshold (product level, or the shop default when 0)");
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!manager);
            if (ImGui::SmallButton("Label")) app.print_product_label(row.product.id);
            ImGui::SameLine();
            if (ImGui::SmallButton("Edit")) app.open_edit_product(row.product.id);
            ImGui::SameLine();
            if (ImGui::SmallButton(row.product.is_active ? "Deactivate" : "Activate")) {
                if (row.product.is_active) {
                    app.request_deactivate(App::DeactivateTarget::Product, row.product.id,
                                           row.product.sku);
                } else {
                    app.set_product_active(row.product.id, true);
                }
            }
            ImGui::EndDisabled();

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- Selected product / adjustment -----------------------------------
    section_heading("Stock adjustment");
    if (!manager) {
        perm_denied("Stock adjustments require the Manager role.");
    } else if (app.inventory_selected_ < 0 ||
               app.inventory_selected_ >= static_cast<int>(app.stock_rows_.size())) {
        empty_state("No product selected", "Select a product above to adjust its stock.");
    } else {
        const auto& row = app.stock_rows_[app.inventory_selected_];
        ImGui::Text("Selected: %s — %s [%s] (on hand: %lld %s)",
                    row.product.sku.c_str(), row.product.name.c_str(),
                    row.supplier_name.empty() ? "No supplier" : row.supplier_name.c_str(),
                    static_cast<long long>(row.quantity_on_hand), row.unit_type.c_str());

        ImGui::Spacing();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputTextWithHint("Delta", "+10 restock / -2 damage",
                                 app.adjust_delta_, sizeof app.adjust_delta_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(210.0f);
        ImGui::Combo("Reason", &app.adjust_reason_index_, kAdjustReasons,
                     IM_ARRAYSIZE(kAdjustReasons));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(240.0f);
        ImGui::InputTextWithHint("Reference", "Reference (e.g. PO-123 or GRN-9)",
                                 app.adjust_reference_, sizeof app.adjust_reference_);

        ImGui::Spacing();
        // UI mirrors the data-layer rule; the repository still enforces it.
        // 19a: a mis-click here moves stock value, so it goes through the shared
        // confirm, which names the product, the delta and the reason.
        if (ImGui::Button("Apply adjustment")) app.request_adjustment_confirmation();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Whole units only; negative results are rejected.");
        ImGui::PopStyleColor();
    }

    if (!app.inventory_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.inventory_message_, app.inventory_error_);
    }
    if (!app.catalog_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.catalog_message_, app.catalog_error_);
    }

    // Categories and suppliers moved to their own pages (Stage 8) so this
    // page stays focused on the product catalog and stock adjustments.

    // ---- Footer ----------------------------------------------------------
    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
