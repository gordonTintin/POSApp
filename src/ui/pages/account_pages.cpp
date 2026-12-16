// My Account and About App pages (Account group).
//
// My Account: profile summary + self-service PIN change (re-authenticates the
// current PIN through UserRepository::authenticate before calling its atomic
// change_pin). About App: version, schema version, DB path and a one-off
// PRAGMA integrity_check. Neither page writes except through App actions.
#include "ui/App.h"

#include "core/Credentials.h"
#include "db/Migration.h"
#include "ui/ui_common.h"

namespace pos::ui {

void draw_my_account_page(App& app) {
    using namespace ui;

    // Stage 25-2: bounded body so a 150% DPI / 720p viewport can scroll the
    // account form internally instead of clipping it.
    BeginPageBody("##account_body");
    section_heading("My account");
    if (!app.current_user_) { EndPageBody(); return; }

    // B4: a persistent banner while the seeded PIN is still in use. The rail is
    // disabled by App::draw_shell; the only way out is the Change PIN button.
    if (app.pin_change_required()) {
        state_banner("PIN change required",
                     "This account still uses the seeded PIN. Choose a new PIN "
                     "below before you can use the till.",
                     tok::accent);
        ImGui::Spacing();
    }

    const auto& u = *app.current_user_;
    if (ImGui::BeginTable("##account", 2, kTableFlags)) {
        ImGui::TableSetupColumn("Field", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        auto row = [](const char* label, const std::string& value) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted(label);
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        row("Username", u.username);
        row("Role", u.role);
        row("Status", u.is_active ? "Active" : "Inactive");
        row("Created", u.created_at.empty() ? "\u2014" : u.created_at);
        row("Last sign-in", u.last_login_at.empty() ? "\u2014" : u.last_login_at);
        ImGui::EndTable();
    }

    section_heading("Change PIN");
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("Current PIN", "re-enter current PIN",
                             app.account_current_pin_, sizeof app.account_current_pin_,
                             ImGuiInputTextFlags_Password);
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("New PIN", "4-32 chars with a digit",
                             app.account_new_pin_, sizeof app.account_new_pin_,
                             ImGuiInputTextFlags_Password);
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("Confirm new PIN", "repeat the new PIN",
                             app.account_confirm_pin_, sizeof app.account_confirm_pin_,
                             ImGuiInputTextFlags_Password);
    if (ImGui::Button("Change PIN", ImVec2(160.0f, 0.0f))) app.change_own_pin();

    if (!app.account_message_.empty()) {
        ImGui::Spacing();
        msg_line(app.account_message_, app.account_error_);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
    EndPageBody();
}

void draw_about_page(App& app) {
    using namespace ui;

    if (app.about_dirty_) app.refresh_about();
    section_heading("About");

    if (app.about_error_) {
        error_state(app.about_info_.c_str());
        return;
    }

    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted(app.about_info_.c_str());
    ImGui::PopStyleColor();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextUnformatted("Database integrity");
    if (ImGui::Button("Run integrity check")) {
        app.about_dirty_ = true;
    }
    if (!app.about_integrity_.empty()) {
        const bool ok = app.about_integrity_ == "ok";
        state_banner(ok ? "Database intact" : "Integrity check reported problems",
                     app.about_integrity_.c_str(), ok ? tok::success : tok::error);
    }

    if (const char* stamp = app.data_as_of()) {
        ImGui::Spacing();
        as_of(stamp);
    }
}

} // namespace pos::ui
