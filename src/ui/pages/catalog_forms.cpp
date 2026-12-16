// Product editor modal: electrical metadata, category/supplier links and
// canonical integer *_cents prices. Create and edit share this form.
//
// Stage 6: grouped into labeled sections (identity, electrical spec, pricing)
// with a clear error banner; integer cents and whole units are surfaced in the
// hints. All validation and writes stay in App::save_product().
#include "ui/App.h"

#include <string>
#include <vector>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_product_form(App& app) {
    using namespace ui;
    ProductForm& f = app.product_form_;
    if (!f.visible) return;

    if (!BeginSmallModal("##product_form", 640.0f)) {
        f.visible = false;
        return;
    }

    const bool editing = f.editing_id != 0;
    big_text(editing ? "Edit product" : "New product", tok::text, 1.3f);
    ImGui::Separator();

    section_heading("Identity");
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("SKU", "unique code", f.sku, sizeof f.sku);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("Barcode", "scannable code", f.barcode, sizeof f.barcode);

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("Name", "display name", f.name, sizeof f.name);

    // Category combo: slot 0 = "No category".
    std::vector<std::string> cat_names{"No category"};
    for (const auto& c : app.categories_)
        cat_names.push_back(c.is_active ? c.name : c.name + " (inactive)");
    std::vector<const char*> cat_ptrs;
    for (const auto& n : cat_names) cat_ptrs.push_back(n.c_str());
    ImGui::SetNextItemWidth(280.0f);
    ImGui::Combo("Category", &f.category_index, cat_ptrs.data(),
                 static_cast<int>(cat_ptrs.size()));

    std::vector<std::string> sup_names{"No supplier"};
    for (const auto& s : app.suppliers_)
        sup_names.push_back(s.is_active ? s.name : s.name + " (inactive)");
    std::vector<const char*> sup_ptrs;
    for (const auto& n : sup_names) sup_ptrs.push_back(n.c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(280.0f);
    ImGui::Combo("Supplier", &f.supplier_index, sup_ptrs.data(),
                 static_cast<int>(sup_ptrs.size()));

    section_heading("Electrical specification");
    ImGui::SetNextItemWidth(140.0f);
    ImGui::Combo("Unit", &f.unit_type_index, pos::core::kUnitTypes,
                 pos::core::kUnitTypeCount);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f);
    ImGui::InputTextWithHint("Voltage", "230V", f.voltage, sizeof f.voltage);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f);
    ImGui::InputTextWithHint("Current / W", "13A / 60W", f.wattage, sizeof f.wattage);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180.0f);
    ImGui::InputTextWithHint("Brand", "Schneider", f.brand, sizeof f.brand);

    section_heading("Pricing (integer cents, tax in basis points)");
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Cost", "cents", f.cost, sizeof f.cost);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Price", "cents", f.price, sizeof f.price);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Tax bps", "1500 = 15%", f.tax_bps, sizeof f.tax_bps);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Reorder", "whole units", f.reorder, sizeof f.reorder);

    char cost_buf[32], price_buf[32];
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::Text("Shows as  cost %s  ·  price %s",
                money_buf(cost_buf, App::parse_i64(f.cost)),
                money_buf(price_buf, App::parse_i64(f.price)));
    ImGui::PopStyleColor();

    if (!editing) {
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputTextWithHint("Opening stock", "whole units", f.opening_stock,
                                 sizeof f.opening_stock);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("whole units");
        ImGui::PopStyleColor();
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Whole units only — change stock with a stock adjustment.");
        ImGui::PopStyleColor();
    }

    if (!f.error.empty()) {
        ImGui::Spacing();
        state_banner("Could not save", f.error.c_str(), tok::error);
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (PrimaryButton(editing ? "Save changes" : "Create product", ImVec2(160.0f, 0.0f))) {
        app.save_product();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
        f = ProductForm{};
        ImGui::CloseCurrentPopup();
    }

    EndSmallModal();
}

void draw_category_form(App& app) {
    using namespace ui;
    CategoryForm& f = app.category_form_;
    if (!f.visible) return;

    if (!BeginSmallModal("##category_form", 460.0f)) {
        f.visible = false;
        return;
    }

    const bool editing = f.editing_id != 0;
    big_text(editing ? "Edit category" : "New category", tok::text, 1.3f);
    ImGui::Separator();
    ImGui::SetNextItemWidth(300.0f);
    ImGui::InputTextWithHint("Name", "e.g. Lighting", f.name, sizeof f.name);
    ImGui::SetNextItemWidth(400.0f);
    ImGui::InputTextWithHint("Description", "optional", f.description, sizeof f.description);

    if (!f.error.empty()) {
        ImGui::Spacing();
        state_banner("Could not save", f.error.c_str(), tok::error);
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (PrimaryButton(editing ? "Save changes" : "Create", ImVec2(160.0f, 0.0f)))
        app.save_category();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
        f = CategoryForm{};
        ImGui::CloseCurrentPopup();
    }
    EndSmallModal();
}

void draw_supplier_form(App& app) {
    using namespace ui;
    SupplierForm& f = app.supplier_form_;
    if (!f.visible) return;

    if (!BeginSmallModal("##supplier_form", 480.0f)) {
        f.visible = false;
        return;
    }

    const bool editing = f.editing_id != 0;
    big_text(editing ? "Edit supplier" : "New supplier", tok::text, 1.3f);
    ImGui::Separator();
    ImGui::SetNextItemWidth(300.0f);
    ImGui::InputTextWithHint("Name", "e.g. Apex Cables", f.name, sizeof f.name);
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("Phone", "optional", f.phone, sizeof f.phone);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("Contact person", "optional", f.contact, sizeof f.contact);
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputTextWithHint("Terms (days)", "0 = due on delivery", f.terms, sizeof f.terms);
    ImGui::SetNextItemWidth(400.0f);
    ImGui::InputTextWithHint("Notes", "optional", f.notes, sizeof f.notes);
    if (editing) {
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Balance due is managed by the payments workflow.");
        ImGui::PopStyleColor();
    }

    if (!f.error.empty()) {
        ImGui::Spacing();
        state_banner("Could not save", f.error.c_str(), tok::error);
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (PrimaryButton(editing ? "Save changes" : "Create", ImVec2(160.0f, 0.0f)))
        app.save_supplier();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
        f = SupplierForm{};
        ImGui::CloseCurrentPopup();
    }
    EndSmallModal();
}

} // namespace pos::ui
