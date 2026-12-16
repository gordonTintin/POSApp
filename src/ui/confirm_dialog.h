#pragma once

// One-question confirmation modal shared by every destructive action.
//
// Usage from a page:
//
//   static ConfirmDialog confirm_void;   // one per action
//   if (ImGui::Button("Void selected sale"))
//       confirm_void.open("Void sale RCP-...?", "This restores stock...");
//   if (confirm_void.draw()) app.void_selected_sale();   // true once on Yes
//
// The dialog never performs the action itself: draw() returns true for exactly
// one frame when the user confirms, and the page forwards to an App action.
// Esc, the X, Cancel and a click outside all count as "No".

#include <functional>
#include <string>
#include <utility>

#include <imgui.h>

namespace pos::ui::ui {

class ConfirmDialog {
public:
    // Shows the dialog and returns true once when the user presses Yes.
    bool draw() {
        if (!open_) return false;

        if (!ImGui::IsPopupOpen("##confirm")) ImGui::OpenPopup("##confirm");
        ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Appearing);
        // A destructive action should require a deliberate press.
        if (!ImGui::BeginPopupModal("##confirm", nullptr,
                                    ImGuiWindowFlags_AlwaysAutoResize)) {
            open_ = false;
            return false;
        }

        ImGui::TextUnformatted(title_.c_str());
        if (!detail_.empty()) {
            ImGui::Spacing();
            ImGui::TextUnformatted(detail_.c_str());
        }
        ImGui::Spacing();
        ImGui::Separator();

        bool confirmed = false;
        if (ImGui::Button(confirm_label_.c_str(), ImVec2(150.0f, 0.0f))) {
            confirmed = true;
            open_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
            open_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return confirmed;
    }

    void open(std::string title, std::string detail = {},
              std::string confirm_label = "Yes, continue") {
        title_         = std::move(title);
        detail_        = std::move(detail);
        confirm_label_ = std::move(confirm_label);
        open_          = true;
    }

    bool is_open() const { return open_; }
    void cancel() { open_ = false; }

    // The per-dialog answer hook. Production never sets it, so a dialog no one
    // configures answers exactly as before. A test sets it on one dialog to
    // record the call and answer without ImGui (see stage25_confirmations_test).
    std::function<bool()> answer;

    // Returns answer() when set, otherwise draw().
    bool wait() { return answer ? answer() : draw(); }

    // Read-only text, for tests and logging (no behaviour depends on these).
    const std::string& title() const { return title_; }
    const std::string& detail() const { return detail_; }

private:
    bool        open_ = false;
    std::string title_;
    std::string detail_;
    std::string confirm_label_ = "Yes, continue";
};

} // namespace pos::ui::ui
