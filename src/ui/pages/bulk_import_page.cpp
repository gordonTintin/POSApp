// Bulk Import page (manager-only): CSV -> validated preview -> atomic commit.
//
// Stage 11. Reading and validation happen in App::preview_import(); nothing is
// written until Commit, which runs every row inside one transaction so a bad
// mid-file row leaves the ledger unchanged (App::commit_import()).
//
// Expected headers (case-sensitive, extra columns are ignored):
//   products:   sku,name,cost_price_cents,selling_price_cents[,tax_rate_bps,
//               reorder_level,opening_stock,unit_type,brand,nominal_voltage,
//               current_or_wattage,category,supplier]
//   categories: name[,description]
//   suppliers:  name[,phone,contact_person,payment_terms_days,notes]
#include "ui/App.h"

#include <string>
#include <vector>

#include "ui/ui_common.h"

namespace pos::ui {

void draw_bulk_import_page(App& app) {
    using namespace ui;

    section_heading("Bulk import");
    static const char* const kKinds[] = {"Products", "Categories", "Suppliers"};
    ImGui::SetNextItemWidth(180.0f);
    // Changing the kind invalidates the current preview (header layout differs).
    // The renderer must not clear the preview itself; it only asks for a new one
    // by resetting the path, which the user re-enters.
    ImGui::Combo("Kind##import", &app.import_kind_, kKinds, IM_ARRAYSIZE(kKinds));

    ImGui::SetNextItemWidth(-260.0f);
    ImGui::InputTextWithHint("##import_path", "path to a .csv file",
                             app.import_path_, sizeof app.import_path_);
    ImGui::SameLine();
    if (ImGui::Button("Preview")) app.preview_import();
    ImGui::SameLine();
    ImGui::BeginDisabled(app.import_cells_.empty());
    if (ImGui::Button("Commit")) app.commit_import();
    ImGui::EndDisabled();
    ImGui::SameLine();
    // Writes a header + example row for this kind so the column layout is not
    // guesswork. Refuses to overwrite an existing file.
    if (ImGui::Button("Download sample CSV"))
        app.save_import_sample(app.import_path_);

    // Summary line.
    int bad = 0;
    for (const auto& e : app.import_errors_) if (!e.empty()) ++bad;
    if (!app.import_cells_.empty()) {
        char summary[160];
        std::snprintf(summary, sizeof summary,
                      "%d row(s) parsed, %d with errors. Nothing is written until Commit.",
                      static_cast<int>(app.import_cells_.size()), bad);
        ImGui::PushStyleColor(ImGuiCol_Text, bad ? tok::warning : tok::text_dim);
        ImGui::TextUnformatted(summary);
        ImGui::PopStyleColor();
    }

    if (app.import_error_) {
        error_state(app.import_message_.c_str());
        return;
    }

    // ---- Preview ---------------------------------------------------------
    if (app.import_cells_.empty()) {
        empty_state("No preview yet", "Choose a kind and a CSV file, then press Preview.");
    } else if (ImGui::BeginTable("##import_preview", 3, kSmartTableFlags, smart_table_height(static_cast<int>(app.import_cells_.size()), false, 80.0f))) {
        ImGui::TableSetupColumn("Row", ImGuiTableColumnFlags_WidthFixed, 60.0f);
        ImGui::TableSetupColumn("Data", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 260.0f);
        ImGui::TableHeadersRow();

        for (std::size_t i = 0; i < app.import_cells_.size(); ++i) {
            const auto& cells = app.import_cells_[i];
            const std::string& err = app.import_errors_[i];
            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextColumn();
            ImGui::Text("%d", static_cast<int>(i + 1));
            ImGui::TableNextColumn();
            std::string joined;
            for (std::size_t c = 0; c < cells.size(); ++c) {
                if (c) joined += " | ";
                joined += cells[c];
            }
            ImGui::TextUnformatted(joined.c_str());
            ImGui::TableNextColumn();
            if (err.empty()) state_badge("OK", tok::success);
            else {
                ImGui::PushStyleColor(ImGuiCol_Text, tok::error);
                ImGui::TextUnformatted(err.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    if (!app.import_message_.empty() && !app.import_error_) {
        ImGui::Spacing();
        msg_line(app.import_message_, false);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
