// Login page: username + PIN form.
//
// Stage 6: centered sign-in card on the MASTER.md background, a large display
// title (Rubik when loaded), labeled fields, a prominent accent CTA, a clear
// error state and a manager/Cashier hint. Enter on the PIN or the button
// signs in; a failed attempt shows the error inline and clears the PIN.
#include "ui/App.h"

#include "ui/ui_common.h"

namespace pos::ui {

void draw_login_page(App& app) {
    using namespace ui;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##login_root", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);

    // Vertically center the card, clamped to the viewport so a short window
    // (1024x720) never pushes the card off the top (Stage 22-1).
    const float avail_y = ImGui::GetContentRegionAvail().y;
    const float off_y = (avail_y - tok::login_card_h) * 0.5f;
    ImGui::SetCursorPosY(off_y > 0.0f ? off_y : 0.0f);
    const float card_w = 440.0f;
    const float off_x = (ImGui::GetWindowWidth() - card_w) * 0.5f;
    ImGui::SetCursorPosX(off_x > 0.0f ? off_x : 0.0f);

    ui::card_style_begin();
    ImGui::BeginChild("##login_card", ImVec2(card_w, 0.0f), true);
    ImGui::Indent(tok::space_xl);

    // Brand / title block.
    big_text("POS System", tok::accent, 1.6f);
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted("Sign in to continue");
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted("Username");
    ImGui::PopStyleColor();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##username", "e.g. admin",
                             app.login_user_, sizeof app.login_user_);

    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted("PIN");
    ImGui::PopStyleColor();
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##pin", "Enter your PIN",
                                 app.login_pin_, sizeof app.login_pin_,
                                 ImGuiInputTextFlags_Password |
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.attempt_login();
    }

    ImGui::Spacing();
    ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(tok::space_lg, tok::space_lg));
    if (PrimaryButton("Sign in", ImVec2(-1.0f, 0.0f))) app.attempt_login();
    ImGui::PopStyleVar();

    if (!app.login_error_.empty()) {
        ImGui::Spacing();
        ui::state_banner("Sign in failed", app.login_error_.c_str(), tok::error);
    }

    ImGui::Spacing();
    ImGui::Spacing();
    ImGui::Separator();
    // No default credentials are shown: the first manager signs in with the
    // account provisioned by the installation and changes their PIN from
    // My Account.
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted("Ask your manager for a PIN. Change your PIN under My Account.");
    ImGui::PopStyleColor();

    ImGui::Unindent(tok::space_xl);
    ImGui::EndChild();
    ui::card_style_end();

    ImGui::End();
}

} // namespace pos::ui
