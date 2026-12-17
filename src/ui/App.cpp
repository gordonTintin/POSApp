#include "App.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "core/BusinessDay.h"
#include "core/CsvParser.h"
#include "db/FileTransaction.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/Stmt.h"
#include "hardware/BarcodeLabel.h"
#include "hardware/ReceiptDelivery.h"
#include "hardware/ReceiptFormatter.h"
#include "hardware/ReceiptPdf.h"
#include "hardware/ReceiptPrinter.h"

// App owns state and behaviour; the per-page renderers live in src/ui/pages/.
#include "ui/ui_common.h"

// Stage 25-1: DPI scale storage (one factor for the whole UI).
namespace {
float g_dpi_scale = 1.0f;
} // namespace
namespace pos::ui::ui {
float dpi_scale() { return g_dpi_scale; }
void set_dpi_scale(float s) {
    if (s < 1.0f) s = 1.0f;
    if (s > 4.0f) s = 4.0f;
    g_dpi_scale = s;
}
} // namespace pos::ui::ui

namespace pos::ui {

namespace fs = std::filesystem;

namespace {
// Tender kinds in combo order; ON_ACCOUNT is not a DB tender_type — it records
// sales.credit_customer_id and keeps tender_type = 'CASH'.
const char* const kTenders[] = {"CASH", "CARD", "MOBILE_MONEY", "ON_ACCOUNT"};
constexpr int kTenderOnAccount = 3;
const char* const kPaymentMethods[] = {"CASH", "MOBILE_MONEY", "CARD", "BANK_TRANSFER"};

// Stage 21: font ownership. One Fonts struct holds every cached ImFont*; the
// pointers are set only AFTER all AddFontFromFileTTF calls and
// io.Fonts->Build(), and cleared by shutdown_theme() before every
// ImGui::DestroyContext() (see src/ui/main.cpp). Never hold ImFont* across a
// context recreate.
struct Fonts {
    ImFont* body    = nullptr;
    ImFont* heading = nullptr;
    ImFont* mono    = nullptr;
    bool    loaded  = false;   // true only when a real .ttf face loaded
    bool    verified = false;
};
Fonts g_fonts;

// Legacy accessors kept for the existing helpers (heading_font() etc.).
// Stage 23-2: body face is Medium (a Regular 15px face reads thin on the light
// canvas); heading is SemiBold. Both are the vendored Inter 18pt static faces.
// Stage 25-1: these are base (scale 1.0) sizes; apply_theme() multiplies them
// by the DPI scale and calls style.ScaleAllSizes(scale) once.
constexpr int kFontSizeBody = 15;
constexpr int kFontSizeSmall = 13;
constexpr int kFontSizeHeading = 20;

// Filesystem-safe stem for a receipt file name: a receipt number contains ':' in
// its timestamp, so anything outside [A-Za-z0-9._-] becomes '-'.
std::string safe_file_stem(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        out.push_back(ok ? c : '-');
    }
    return out.empty() ? std::string("receipt") : out;
}

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
} // namespace

// ---------------------------------------------------------------------------
// Theme + fonts (Stage 21 light SaaS direction; geometric sans from
// assets/fonts/, ImGui default fallback when absent)
// ---------------------------------------------------------------------------
// Resolves a candidate font file against the known assets/fonts/ directories.
static fs::path resolve_font_file(const char* dir_rel, const char* filename) {
    const char* const kFontDirs[] = {
        "assets/fonts",
        "../assets/fonts",
        "../../assets/fonts",
        "../../../assets/fonts",
#ifdef POS_APP_SOURCE_DIR
        POS_APP_SOURCE_DIR "/assets/fonts",
#endif
    };
    (void)dir_rel;
    for (const char* rel : kFontDirs) {
        const fs::path p = fs::path(rel) / filename;
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p;
    }
    return {};
}

void pos::ui::ui::apply_theme() {
    ImGuiStyle& s = ImGui::GetStyle();

    // Windows / surfaces.
    s.WindowRounding    = tok::round_md;
    s.WindowBorderSize  = 0.0f;
    s.WindowPadding     = ImVec2(tok::space_lg, tok::space_lg);
    s.ChildRounding     = tok::round_lg;
    s.ChildBorderSize   = 1.0f;
    s.FrameRounding     = tok::round_md;
    s.FramePadding      = ImVec2(tok::space_md, tok::space_md);
    s.PopupRounding     = tok::round_md;
    s.ScrollbarRounding = tok::round_xl;
    s.GrabRounding      = tok::round_sm;
    s.TabRounding       = tok::round_sm;
    s.ItemSpacing       = ImVec2(tok::space_md, tok::space_md);
    s.ItemInnerSpacing  = ImVec2(tok::space_sm, tok::space_sm);
    s.CellPadding       = ImVec2(tok::space_md, tok::space_md);
    s.ScrollbarSize     = 14.0f;
    s.FrameBorderSize   = 1.0f;

    // Colors (MASTER.md palette, 0..1).
    auto set = [&s](ImGuiCol idx, ImVec4 v) { s.Colors[idx] = v; };
    set(ImGuiCol_WindowBg,          tok::bg);
    set(ImGuiCol_ChildBg,           tok::child_bg);
    set(ImGuiCol_PopupBg,           tok::card);
    set(ImGuiCol_Border,            tok::border);
    set(ImGuiCol_BorderShadow,      tok::bg);
    set(ImGuiCol_FrameBg,           tok::muted);
    set(ImGuiCol_FrameBgHovered,    tok::frame_hover);
    set(ImGuiCol_FrameBgActive,     tok::frame_active);
    set(ImGuiCol_TitleBg,           tok::title_bg);
    set(ImGuiCol_TitleBgActive,     tok::secondary);
    set(ImGuiCol_TitleBgCollapsed,  tok::title_bg);
    set(ImGuiCol_MenuBarBg,         tok::title_bg);
    set(ImGuiCol_ScrollbarBg,       tok::bg);
    set(ImGuiCol_ScrollbarGrab,     tok::border);
    set(ImGuiCol_ScrollbarGrabHovered, tok::frame_hover);
    set(ImGuiCol_ScrollbarGrabActive, tok::frame_active);
    set(ImGuiCol_CheckMark,         tok::accent);
    set(ImGuiCol_SliderGrab,        tok::accent);
    set(ImGuiCol_SliderGrabActive,  tok::accent_lo);
    // Stage 23-2: Vista-style buttons — white fill, 1px border, #EEF2FF hover,
    // accent-tinted pressed state, 6px radius. Primary actions use
    // ui::PrimaryButton() (solid blue + white text) so they stand apart.
    set(ImGuiCol_Button,            tok::btn_fill);
    set(ImGuiCol_ButtonHovered,     tok::btn_hover);
    set(ImGuiCol_ButtonActive,      tok::btn_active);
    set(ImGuiCol_Text,              tok::text);
    s.FrameRounding     = tok::btn_radius;
    s.FrameBorderSize   = 1.0f;
    set(ImGuiCol_TextSelectedBg,    tok::accent_bg);
    set(ImGuiCol_TableHeaderBg,     tok::muted);
    set(ImGuiCol_TableBorderStrong, tok::border);
    set(ImGuiCol_TableBorderLight,  tok::divisor);
    set(ImGuiCol_TableRowBg,        tok::card);
    set(ImGuiCol_TableRowBgAlt,     tok::card);
    set(ImGuiCol_Header,            tok::frame_hover);
    set(ImGuiCol_HeaderHovered,     tok::frame_hover);
    set(ImGuiCol_HeaderActive,      tok::frame_active);
    set(ImGuiCol_Separator,         tok::border);
    set(ImGuiCol_SeparatorHovered,  tok::frame_hover);
    set(ImGuiCol_SeparatorActive,   tok::frame_active);
    set(ImGuiCol_ResizeGrip,        tok::border);
    set(ImGuiCol_ResizeGripHovered, tok::frame_hover);
    set(ImGuiCol_ResizeGripActive,  tok::frame_active);
    set(ImGuiCol_Tab,               tok::muted);
    set(ImGuiCol_TabHovered,        tok::frame_hover);
    set(ImGuiCol_TabActive,         tok::secondary);
    set(ImGuiCol_TabUnfocused,      tok::muted);
    set(ImGuiCol_TabUnfocusedActive,tok::frame_hover);
    set(ImGuiCol_Text,              tok::text);
    set(ImGuiCol_TextDisabled,      tok::text_faint);
    set(ImGuiCol_PlotHistogram,     tok::accent);
    set(ImGuiCol_PlotHistogramHovered, tok::accent_hi);
    set(ImGuiCol_NavHighlight,      tok::accent);

    // ---- DPI scale (Stage 25-1) ----------------------------------------
    // One factor for the whole UI: fonts are loaded at base*scale and the style
    // is scaled once via ScaleAllSizes(scale) (WindowPadding, FramePadding,
    // ItemSpacing, CellPadding, rounding, ScrollbarSize all follow). No
    // FontGlobalScale (it scales glyphs but not whitespace).
    const float dpi = ui::dpi_scale();
    if (dpi != 1.0f) {
        // Capture the base metrics first (ScaleAllSizes scales the live style
        // in place), so the header/scrollbar sizes are not double-scaled when
        // apply_theme() is called again on the same style.
        const ImVec2 base_window_padding = s.WindowPadding;
        const ImVec2 base_frame_padding  = s.FramePadding;
        const ImVec2 base_item_spacing   = s.ItemSpacing;
        const float base_scrollbar       = s.ScrollbarSize;
        s.WindowPadding = base_window_padding;
        s.FramePadding  = base_frame_padding;
        s.ItemSpacing   = base_item_spacing;
        s.ScrollbarSize = base_scrollbar;
        s.ScaleAllSizes(dpi);
    }

    // ---- Fonts ---------------------------------------------------------
    // Stage 21: try a geometric-sans candidate list under assets/fonts/ in
    // priority order, then fall back to ImGui's built-in default font so the
    // layout always works (a missing .ttf logs a warning, never crashes).
    ImGuiIO& io = ImGui::GetIO();
    struct FaceSpec { const char* regular; const char* medium; const char* bold; };
    const FaceSpec kCandidates[] = {
        {"Inter_18pt-Regular.ttf", "Inter_18pt-Medium.ttf", "Inter_18pt-SemiBold.ttf"},
        {"Inter-Regular.ttf",      "Inter-Medium.ttf",      "Inter-SemiBold.ttf"},
        {"Manrope-Regular.ttf",    "Manrope-Medium.ttf",    "Manrope-SemiBold.ttf"},
        {"DMSans-Regular.ttf",     "DMSans-Medium.ttf",     "DMSans-Bold.ttf"},
        {"DM-Sans-Regular.ttf",    "DM-Sans-Medium.ttf",    "DM-Sans-Bold.ttf"},
    };
    const FaceSpec* chosen = nullptr;
    for (const FaceSpec& c : kCandidates) {
        if (!resolve_font_file(nullptr, c.regular).empty()) { chosen = &c; break; }
    }

    // Never cache an ImFont* across AddFont* calls: the atlas arena can
    // reallocate until Build() runs. Record indices, Build once, then take the
    // pointers. (Fonts[] is append-only until Build().)
    int body_index = -1, medium_index = -1, bold_index = -1, head_index = -1;
    const ImWchar* ranges = io.Fonts->GetGlyphRangesDefault();
    if (chosen) {
        const fs::path rb = resolve_font_file(nullptr, chosen->regular);
        const fs::path rm = resolve_font_file(nullptr, chosen->medium);
        const fs::path rbo = resolve_font_file(nullptr, chosen->bold);
        auto add = [&](const fs::path& p, float size, int oversample) -> int {
            if (p.empty()) return -1;
            ImFontConfig c{};
            c.OversampleH = oversample;
            c.OversampleV = 2;
            return io.Fonts->AddFontFromFileTTF(p.u8string().c_str(), size, &c, ranges)
                       ? static_cast<int>(io.Fonts->Fonts.Size) - 1
                       : -1;
        };
        // Stage 23-2: body face = Medium (Regular reads thin on the light
        // canvas); keep the Regular as the fallback if Medium is absent.
        const float body_px = static_cast<float>(kFontSizeBody) * dpi;
        const float head_px = static_cast<float>(kFontSizeHeading) * dpi;
        const float small_px = static_cast<float>(kFontSizeSmall) * dpi;
        body_index   = rm.empty() ? add(rb, body_px, 2) : add(rm, body_px, 2);
        if (body_index < 0)
            body_index = add(rb, body_px, 2);
        medium_index = add(rm, body_px, 2);
        head_index   = add(rbo, head_px, 2);
        bold_index   = add(rbo, small_px, 2);
    }
    // Derive "custom loaded" from ACTUAL successful loads, not from the mere
    // presence of a directory (older bug).
    const bool custom_loaded = body_index >= 0;
    if (!custom_loaded) {
        io.Fonts->AddFontDefault();
        body_index = static_cast<int>(io.Fonts->Fonts.Size) - 1;
        std::fprintf(stderr,
                     "POS: warning: no font files matched in assets/fonts/; "
                     "falling back to the ImGui default font\n");
        std::fflush(stderr);
    }

    // Rasterise now: stabilises every ImFont so the cached pointers are safe
    // for the lifetime of this ImGui context.
    io.Fonts->Build();

    g_fonts = Fonts{};
    g_fonts.body    = io.Fonts->Fonts[body_index];
    g_fonts.heading = head_index >= 0 ? io.Fonts->Fonts[head_index] : g_fonts.body;
    g_fonts.mono    = body_index >= 0 ? io.Fonts->Fonts[body_index] : nullptr;
    g_fonts.loaded  = custom_loaded;
    io.FontDefault = g_fonts.body;
}

// Startup self-check (theme-3): every cached pointer must be non-null and be
// one of the current context's ImFontAtlas faces. Returns false and logs on
// failure.
bool pos::ui::ui::verify_fonts() {
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx) {
        std::fprintf(stderr, "POS: warning: font self-check has no ImGui context\n");
        return false;
    }
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    auto member = [&](ImFont* f) {
        if (!f || !atlas) return false;
        for (int i = 0; i < atlas->Fonts.Size; ++i)
            if (atlas->Fonts[i] == f) return true;
        return false;
    };
    const bool ok = member(g_fonts.body) && member(g_fonts.heading) && member(g_fonts.mono);
    g_fonts.verified = ok;
    if (!ok) {
        std::fprintf(stderr,
                     "POS: warning: font self-check failed (stale ImFont* after "
                     "context change); using default font\n");
        std::fflush(stderr);
        if (atlas && atlas->Fonts.Size > 0) {
            g_fonts.body = g_fonts.heading = g_fonts.mono = atlas->Fonts[0];
            ImGui::GetIO().FontDefault = g_fonts.body;
            g_fonts.loaded = false;
        }
    } else if (g_fonts.loaded) {
        std::printf("POS: fonts = custom (%s)\n", g_fonts.body ? "body+heading" : "?");
    } else {
        std::printf("POS: fonts = ImGui default (fallback)\n");
    }
    std::fflush(stdout);
    return ok;
}

// Clear every cached ImFont* BEFORE ImGui::DestroyContext() is called.
void pos::ui::ui::shutdown_theme() {
    g_fonts = Fonts{};
}

ImFont* pos::ui::ui::heading_font() {
    return g_fonts.heading;
}

ImFont* pos::ui::ui::body_font() {
    return g_fonts.body;
}

ImFont* pos::ui::ui::mono_font() {
    return g_fonts.mono;
}

bool pos::ui::ui::custom_fonts_loaded() {
    return g_fonts.loaded;
}

App::App(pos::db::DatabaseManager& db)
    : db_(db),
      users_(db),
      products_(db),
      sales_(db),
      categories_repo_(db),
      suppliers_repo_(db),
      reports_(db),
      payments_repo_(db),
      expenses_repo_(db),
      reminders_repo_(db),
      settings_repo_(db),
      customers_repo_(db),
      transfers_repo_(db),
      purchase_orders_repo_(db),
      supplier_bills_repo_(db),
      reversals_repo_(db),
      audit_repo_(db),
      scanner_([this](const std::string& code) { submit_code(code); }) {
    std::snprintf(dash_date_, sizeof dash_date_, "%s", today_iso().c_str());
    std::snprintf(sales_date_, sizeof sales_date_, "%s", today_iso().c_str());
    std::snprintf(pay_date_, sizeof pay_date_, "%s", today_iso().c_str());
    std::snprintf(exp_from_, sizeof exp_from_, "%s", today_iso().c_str());
    std::snprintf(exp_to_, sizeof exp_to_, "%s", today_iso().c_str());
    std::snprintf(exp_date_, sizeof exp_date_, "%s", today_iso().c_str());
    std::snprintf(reminder_due_date_, sizeof reminder_due_date_, "%s", today_iso().c_str());
    std::snprintf(rep_date_, sizeof rep_date_, "%s", today_iso().c_str());
}

// ---------------------------------------------------------------------------
// Event / frame entry points
// ---------------------------------------------------------------------------
void App::handle_event(const SDL_Event& e) {
    if (!current_user_) return;
    ImGuiIO& io = ImGui::GetIO();

    // Hardware keyboard-wedge scanner: collect raw text only when ImGui is
    // not already feeding a text field, then submit the buffer on Enter.
    if (e.type == SDL_TEXTINPUT && !io.WantTextInput) {
        for (const char* p = e.text.text; *p; ++p) scanner_.feed_key(*p);
    } else if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_RETURN && !io.WantTextInput) {
        scanner_.feed_key('\r');
    }
}

void App::draw() {
    if (!current_user_) {
        draw_login();
    } else {
        draw_shell();
    }
    // A refresh is one frame: clear the flag after the page that triggered it
    // has painted, so the "refreshing" marker is honest (no lingering spinner).
    refresh_done();
}

void App::draw_login() { draw_login_page(*this); }

// ---------------------------------------------------------------------------
// Authenticated shell
// ---------------------------------------------------------------------------
const char* App::page_title(PageId page) const {
    switch (page) {
        case PageId::Checkout:       return "Checkout";
        case PageId::Inventory:      return "Electrical Inventory";
        case PageId::SalesVoid:      return "Sales / Void";
        case PageId::Categories:     return "Categories";
        case PageId::Suppliers:      return "Suppliers";
        case PageId::Payments:       return "Payments";
        case PageId::Expenses:       return "Expenses";
        case PageId::DueReminders:   return "Due Reminders";
        case PageId::Customers:      return "Customers";
        case PageId::Transfers:      return "Transfers";
        case PageId::PurchaseOrders: return "Purchase Orders";
        case PageId::SupplierBills:  return "Supplier Bills";
        case PageId::Reports:        return "Reports";
        case PageId::Dashboard:      return "Dashboard";
        case PageId::UserManagement: return "User Management";
        case PageId::Settings:       return "Settings";
        case PageId::ActivityLog:    return "Activity Log";
        case PageId::BulkImport:     return "Bulk Import";
        case PageId::MyAccount:      return "My Account";
        case PageId::About:          return "About App";
    }
    return "POS";
}

// Stage 21: top header bar replacing the old ImGui menu bar. Holds the page
// title, a search box that only calls the active page's EXISTING search
// action (Checkout / Inventory / Sales), a quick-actions slot, and the session
// control (user name, role badge, Sign out -> sign_out()). The search box
// uses plain InputText with no SetKeyboardFocusHere, so it never steals focus
// from the Checkout scanner field; while it IS focused ImGui sets
// io.WantTextInput and the scanner pauses, as designed.
void App::draw_header_bar() {
    const bool manager = current_user_->is_manager();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = ui::tok::header_height * ui::dpi_scale();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImColor(ui::tok::card));
    dl->AddLine(ImVec2(p.x, p.y + h), ImVec2(p.x + w, p.y + h), ImColor(ui::tok::border));

    // Vertical centering helper for the row items.
    const float row_y = p.y + (h - ImGui::GetFrameHeight()) * 0.5f;

    // ---- Title ---------------------------------------------------------------
    ImGui::SetCursorScreenPos(ImVec2(p.x + ui::tok::space_xxl, row_y));
    {
        ui::ScopedFont hf(ui::heading_font());
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok::text);
        ImGui::TextUnformatted(page_title(page_));
        ImGui::PopStyleColor();
    }

    // ---- Session on the right ------------------------------------------------
    const float sign_w = 96.0f;
    const float right_pad = ui::tok::space_xxl;
    const float measure = ImGui::GetFontSize();
    // ImGui default font builds glyphs at 13px; CalcTextSize is exact for the
    // current font. Use the fixed padding values the badge/button apply.
    const float badge_w = ImGui::CalcTextSize(current_user_->role.c_str()).x +
                          2.0f * ui::tok::space_md;
    const float frame_h = ImGui::GetFrameHeight();
    const float name_w = ImGui::CalcTextSize(current_user_->username.c_str()).x;
    const float mid_y = p.y + (h - frame_h) * 0.5f;
    float rx = p.x + w - right_pad - sign_w;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::tok::space_lg, 6.0f));
    ImGui::SetCursorScreenPos(ImVec2(rx, mid_y));
    if (ImGui::Button("Sign out", ImVec2(sign_w, 0.0f))) sign_out();
    ImGui::PopStyleVar();
    rx -= ui::tok::space_lg + badge_w;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::tok::space_md, 2.0f));
    ImGui::SetCursorScreenPos(ImVec2(rx, mid_y));
    // Role badge: Manager = accent, Cashier = neutral. Role text always present.
    ui::state_badge(current_user_->role.c_str(),
                    manager ? ui::tok::accent : ui::tok::neutral_bg,
                    manager ? ui::tok::on_accent : ui::tok::text);
    ImGui::PopStyleVar();
    rx -= ui::tok::space_lg + name_w;
    ImGui::SetCursorScreenPos(ImVec2(rx, mid_y));
    ImGui::PushStyleColor(ImGuiCol_Text, ui::tok::text_dim);
    ImGui::TextUnformatted(current_user_->username.c_str());
    ImGui::PopStyleColor();
    (void)measure;

    // ---- Search box (existing actions only) ----------------------------------
    // Shown only on pages that already own a search action:
    //   Checkout  -> search_buf_ + submit_code()
    //   Inventory -> search_buf_ + submit_code() (inventory render filters on it)
    //   Sales     -> filters the sale list by receipt/text (existing search_buf_)
    if (!pin_change_required() &&
        (page_ == PageId::Checkout || page_ == PageId::Inventory ||
         page_ == PageId::SalesVoid)) {
        const float avail = rx - (p.x + ui::tok::space_xxl) - ui::tok::space_xxl;
        float sw = avail < 240.0f ? avail : 240.0f;
        if (sw > 120.0f) {
            const float search_right = rx - ui::tok::space_xxl;
            ImGui::SetCursorScreenPos(ImVec2(search_right - sw, row_y));
            ImGui::SetNextItemWidth(sw);
            const char* hint = page_ == PageId::Checkout  ? "Search products (name or SKU)"
                               : page_ == PageId::Inventory ? "Search inventory"
                                                            : "Search sales (receipt / cashier)";
            const bool entered = ImGui::InputTextWithHint(
                "##header_search", hint, header_search_buf_,
                sizeof header_search_buf_, ImGuiInputTextFlags_EnterReturnsTrue);
            if ((page_ == PageId::Checkout || page_ == PageId::Inventory) &&
                std::strcmp(search_buf_, header_search_buf_) != 0) {
                // Mirror into the page's existing search buffer (same 128-byte
                // buffer the in-page search field edits); the page's own
                // Search/Enter action picks it up unchanged.
                std::snprintf(search_buf_, sizeof search_buf_, "%s", header_search_buf_);
            }
            if (entered) {
                if (page_ == PageId::Checkout) {
                    // Reuse the Checkout search action exactly as the page does.
                    std::snprintf(search_buf_, sizeof search_buf_, "%s", header_search_buf_);
                    submit_code(search_buf_);
                } else if (page_ == PageId::Inventory) {
                    std::snprintf(search_buf_, sizeof search_buf_, "%s", header_search_buf_);
                }
            }
        }
    }

    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + ui::tok::space_sm));
}

void App::draw_shell() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::tok::bg);
    ImGui::Begin("POS System", nullptr,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    // ---- Header bar ----------------------------------------------------------
    draw_header_bar();

    // ---- Labeled frosted-pill rail (left, Stage 22-2) --------------------------
    // Widened to rail_width_wide (~210 px) and drawn as a light panel with a
    // rounded alpha-fill pill per row (icon + label inside the pill). The rail
    // is a bordered child whose height is what remains below the header bar;
    // it scrolls if the viewport is too short for every entry.
    const float rail_h = ImGui::GetContentRegionAvail().y - ui::tok::space_sm;
    ImGui::SetCursorPosX(0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::tok::space_md, ui::tok::space_md));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::tok::card);
    ImGui::BeginChild("##nav_rail", ImVec2(ui::tok::rail_width_wide * ui::dpi_scale(), rail_h), true);
    // B4: a user who must change PIN cannot navigate. My Account (in the
    // content pane) stays usable; Sign out stays in the header bar.
    if (pin_change_required()) {
        ImGui::BeginDisabled();
        draw_nav_rail();
        ImGui::EndDisabled();
    } else {
        draw_nav_rail();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    // ---- Page content (right) --------------------------------------------------
    ImGui::SameLine();
    const float content_w = ImGui::GetContentRegionAvail().x;
    const float content_h = ImGui::GetContentRegionAvail().y;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(ui::tok::space_xl, ui::tok::space_lg));
    // Stage 24-4: the PAGE never scrolls. Tables/lists scroll inside their own
    // bounded children (smart_table_height / ScrollY); the page's actions and
    // totals stay visible. The content child is still sized to the remaining
    // space, but no vertical scrollbar is offered for it.
    ImGui::BeginChild("##page_content", ImVec2(content_w, content_h), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (lookup_dirty_) refresh_catalog_lookups();
    draw_page(page_);
    ImGui::EndChild();
    ImGui::PopStyleVar();

    // Modal editors (opened from the catalog/inventory pages). Rendered every
    // frame, outside both children, so ImGui can open/close them independently
    // of the page that requested them.
    draw_product_form(*this);
    draw_category_form(*this);
    draw_supplier_form(*this);
    draw_confirmations();

    // 19b-1: Checkout hotkeys. Handled after every modal has been drawn, so a
    // key pressed while any dialog is open is ignored, and never while a text
    // field wants the key. F1 and F2 call the same actions the buttons call.
    handle_checkout_hotkeys();

    ImGui::End();
}

// 19b-1: F1 = Complete sale, F2 = Print last receipt, only on Checkout, only
// with no dialog open and no text field focused. Enter is NOT a hotkey: it stays
// the scanner terminator in handle_event().
void App::handle_checkout_hotkeys() {
    if (!current_user_ || page_ != PageId::Checkout) return;
    // A dialog is up: never act behind it. Every modal lives in draw_confirmations()
    // or the catalog forms; check both the confirmation set and any open popup.
    if (any_dialog_open()) return;
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;

    const bool f1 = ImGui::IsKeyPressed(ImGuiKey_F1, false);
    const bool f2 = ImGui::IsKeyPressed(ImGuiKey_F2, false);
    dispatch_hotkey(f1, f2);
}

// 19b-1: one dispatch point for the two hotkeys, so the test can drive it with
// a synthetic key press and the guards cannot drift from the real routing.
void App::dispatch_hotkey(bool f1, bool f2) {
    if (!current_user_ || page_ != PageId::Checkout) return;
    if (any_dialog_open()) return;
    // In the app a text field always implies an ImGui context; headless there is
    // none, so only consult WantTextInput when a context exists.
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) return;
    if (f1) {
        if (can_complete_sale()) complete_sale();
    } else if (f2) {
        print_last_receipt();
    }
}

// The same four guards "Complete sale" relies on, plus the tender rule that
// complete_sale() enforces deeper (once, so the button and F1 cannot drift).
bool App::can_complete_sale() const {
    if (!current_user_ || cart_.empty()) return false;
    if (tender_index_ < 0 || tender_index_ >= IM_ARRAYSIZE(kTenders)) return false;
    if (tender_index_ == kTenderOnAccount) {
        // The on-account path is refused deeper with its own message; F1 must
        // not silently do nothing for it, so treat it as "no cash cover".
        return false;
    }
    // Stage 26.2: money inputs are KSh major units at the UI boundary; the
    // stored unit stays integer minor units. A malformed input must not pass
    // the guard (complete_sale refuses it with a message).
    const auto disc = ui::major_to_cents(discount_buf_);
    if (!disc) return false;
    const std::int64_t discount = std::max<std::int64_t>(0, *disc);
    const Totals totals = compute_totals(cart_, discount, nullptr);
    if (tender_index_ == 0) {
        // CASH needs the tendered amount to cover the total.
        const auto tend = ui::major_to_cents(tendered_buf_);
        return tend && *tend >= totals.grand;
    }
    // Card / mobile: exact tender, no change.
    return true;
}

// True while any confirmation dialog is waiting for an answer. The catalog forms
// are ImGui modals; an open ImGui popup covers those.
bool App::any_dialog_open() const {
    if (confirm_void_.is_open() || confirm_deactivate_.is_open() ||
        confirm_mark_overdue_.is_open() || confirm_reverse_.is_open() ||
        confirm_reverse_customer_.is_open() || confirm_receive_po_.is_open() ||
        confirm_cancel_po_.is_open() || confirm_reverse_bill_.is_open() ||
        confirm_adjust_.is_open())
        return true;
    // IsPopupOpen needs a context; headless there is none (and no popups).
    if (!ImGui::GetCurrentContext()) return false;
    return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
}

void App::clear_post_sale() {
    post_sale_ = PostSalePanel{};
}

bool App::is_manager() const {
    return current_user_ && current_user_->is_manager();
}

// ---- Stage 19a test surface (see App.h) -----------------------------------
void App::test_sign_in(const std::string& user, const std::string& pin) {
    std::snprintf(login_user_, sizeof login_user_, "%s", user.c_str());
    std::snprintf(login_pin_, sizeof login_pin_, "%s", pin.c_str());
    attempt_login();
}

void App::test_select_stock(std::int64_t product_id) {
    if (stock_dirty_) refresh_stock();
    inventory_selected_ = -1;
    for (std::size_t i = 0; i < stock_rows_.size(); ++i)
        if (stock_rows_[i].product.id == product_id) {
            inventory_selected_ = static_cast<int>(i);
            break;
        }
}

void App::test_set_adjustment(const std::string& delta, int reason_index,
                              const std::string& reference) {
    std::snprintf(adjust_delta_, sizeof adjust_delta_, "%s", delta.c_str());
    adjust_reason_index_ = reason_index;
    std::snprintf(adjust_reference_, sizeof adjust_reference_, "%s", reference.c_str());
}

void App::test_pin_assign(const std::string& current_pin, const std::string& new_pin,
                          const std::string& confirm_pin) {
    std::snprintf(account_current_pin_, sizeof account_current_pin_, "%s", current_pin.c_str());
    std::snprintf(account_new_pin_, sizeof account_new_pin_, "%s", new_pin.c_str());
    std::snprintf(account_confirm_pin_, sizeof account_confirm_pin_, "%s", confirm_pin.c_str());
}

bool App::pin_change_required() const {
    return current_user_ && current_user_->must_change_pin;
}

std::int64_t App::main_location_id() {
    return pos::db::LocationRepository(db_).main_location_id();
}

// ---------------------------------------------------------------------------
// Navigation rail + page dispatcher
// ---------------------------------------------------------------------------
void App::go_to(PageId page) {
    if (page_ == page) return;
    page_ = page;
    // Switching pages refreshes that page's data on its next render (the
    // pages call their refresh action when their dirty flag is set).
    if (page == PageId::Inventory)  stock_dirty_ = true;
    if (page == PageId::Dashboard)  dash_dirty_ = true;
    // Stage 23-5: the Checkout quick-pick strip reuses the dashboard's
    // top-sellers read (dash_top_items_) and stock_rows_; mark them stale on
    // entry so the strip is populated without a new query.
    if (page == PageId::Checkout) { dash_dirty_ = true; stock_dirty_ = true; }
    if (page == PageId::SalesVoid)  sales_dirty_ = true;
    if (page == PageId::Payments)   payments_dirty_ = true;
    if (page == PageId::Expenses)   expenses_dirty_ = true;
    if (page == PageId::DueReminders) reminders_dirty_ = true;
    if (page == PageId::Customers)   customers_dirty_ = true;
    if (page == PageId::Transfers)   transfers_dirty_ = true;
    if (page == PageId::PurchaseOrders) po_dirty_ = true;
    if (page == PageId::SupplierBills) bills_dirty_ = true;
    if (page == PageId::UserManagement) users_dirty_ = true;
    if (page == PageId::Settings)   settings_dirty_ = true;
    if (page == PageId::ActivityLog) audit_dirty_ = true;
    if (page == PageId::About)      about_dirty_ = true;
    if (page == PageId::Reports)    reports_dirty_ = true;
}

namespace {
// Stage 21: in-tree vector/text glyph identifiers for the slim rail. No icon
// font is loaded — each glyph is drawn with the window draw list so a tiny
// 72px rail never depends on an external asset. The tooltip always carries
// the full page name (state is never icon- or color-only).
enum class RailGlyph {
    Cart, Box, Receipt, Tag, Truck, Wallet, Coin, Bell, User, Swap, Clipboard,
    Bill, Chart, Gauge, Users, Gear, Log, Upload, Key, Info,
};

struct RailEntry {
    const char* label;
    PageId      page;
    RailGlyph   glyph;
};

// Draws a 16x16 simple vector glyph centered on `c`.
void draw_glyph(ImDrawList* dl, RailGlyph g, ImVec2 c, ImU32 col) {
    const float s = 7.0f;
    const float t = 1.6f;
    auto line = [&](float x0, float y0, float x1, float y1) {
        dl->AddLine(ImVec2(c.x + x0 * s, c.y + y0 * s), ImVec2(c.x + x1 * s, c.y + y1 * s), col, t);
    };
    auto box = [&](float x0, float y0, float x1, float y1, bool fill) {
        const ImVec2 a(c.x + x0 * s, c.y + y0 * s);
        const ImVec2 b(c.x + x1 * s, c.y + y1 * s);
        if (fill) dl->AddRectFilled(a, b, col, 1.5f);
        else      dl->AddRect(a, b, col, 1.5f, 0, t);
    };
    auto dot = [&](float x, float y, float r) {
        dl->AddCircleFilled(ImVec2(c.x + x * s, c.y + y * s), r, col, 10);
    };
    switch (g) {
        case RailGlyph::Cart:      box(-1.0f, -0.3f, -0.3f, 0.8f, false); line(-1.0f, -0.8f, -0.2f, -0.8f);
                                   line(-0.2f, -0.8f, 0.3f, 0.55f); line(0.3f, 0.55f, 0.95f, 0.55f);
                                   dot(-0.25f, 1.05f, 1.6f); dot(0.75f, 1.05f, 1.6f); break;
        case RailGlyph::Box:       box(-0.75f, -0.65f, 0.75f, 0.75f, false); line(-0.75f, -0.15f, 0.75f, -0.15f);
                                   line(0.0f, -0.65f, 0.0f, -0.15f); break;
        case RailGlyph::Receipt:   box(-0.55f, -0.85f, 0.55f, 0.85f, false);
                                   line(-0.25f, -0.35f, 0.25f, -0.35f); line(-0.25f, 0.05f, 0.25f, 0.05f); break;
        case RailGlyph::Tag:       box(-0.6f, -0.15f, 0.7f, 0.75f, false); line(-0.6f, -0.15f, -0.15f, -0.75f);
                                   line(-0.15f, -0.75f, 0.7f, -0.75f); line(0.7f, -0.75f, 0.7f, -0.15f);
                                   dot(-0.2f, 0.3f, 1.4f); break;
        case RailGlyph::Truck:     box(-0.85f, -0.45f, 0.15f, 0.45f, false); box(0.15f, -0.15f, 0.85f, 0.45f, false);
                                   dot(-0.45f, 0.65f, 1.6f); dot(0.55f, 0.65f, 1.6f); break;
        case RailGlyph::Wallet:    box(-0.85f, -0.55f, 0.85f, 0.55f, false); dot(0.45f, 0.0f, 1.4f); break;
        case RailGlyph::Coin:      dl->AddCircle(c, 7.0f, col, 14, t); line(-0.25f, -0.3f, 0.25f, -0.3f);
                                   line(0.25f, -0.3f, -0.1f, 0.0f); line(-0.1f, 0.0f, 0.25f, 0.3f);
                                   line(0.25f, 0.3f, -0.25f, 0.3f); break;
        case RailGlyph::Bell:      dl->AddCircle(c, 6.0f, col, 14, t); line(-0.45f, 0.5f, 0.45f, 0.5f);
                                   dot(0.0f, 0.72f, 1.4f); break;
        case RailGlyph::User:      dl->AddCircle(ImVec2(c.x, c.y - 3.0f), 3.0f, col, 12, t);
                                   line(-0.7f, 0.75f, 0.7f, 0.75f); break;
        case RailGlyph::Swap:      line(-0.8f, -0.35f, 0.8f, -0.35f); line(-0.4f, -0.75f, -0.8f, -0.35f);
                                   line(0.8f, 0.35f, -0.8f, 0.35f); line(0.4f, 0.75f, 0.8f, 0.35f); break;
        case RailGlyph::Clipboard: box(-0.6f, -0.75f, 0.6f, 0.85f, false); box(-0.25f, -0.95f, 0.25f, -0.6f, true);
                                   line(-0.3f, -0.1f, 0.3f, -0.1f); line(-0.3f, 0.35f, 0.3f, 0.35f); break;
        case RailGlyph::Bill:      box(-0.55f, -0.85f, 0.55f, 0.85f, false); line(-0.25f, -0.35f, 0.25f, -0.35f);
                                   line(-0.25f, 0.05f, 0.25f, 0.05f); line(-0.25f, 0.4f, 0.1f, 0.4f); break;
        case RailGlyph::Chart:     line(-0.75f, 0.75f, 0.75f, 0.75f); line(-0.45f, 0.75f, -0.45f, 0.05f);
                                   line(0.0f, 0.75f, 0.0f, -0.45f); line(0.45f, 0.75f, 0.45f, -0.1f); break;
        case RailGlyph::Gauge:     dl->AddCircle(c, 7.0f, col, 14, t); line(0.0f, 0.0f, 0.45f, -0.45f); break;
        case RailGlyph::Users:     dl->AddCircle(ImVec2(c.x - 2.5f, c.y - 3.0f), 2.6f, col, 10, t);
                                   dl->AddCircle(ImVec2(c.x + 2.8f, c.y - 3.0f), 2.2f, col, 10, t);
                                   line(-0.9f, 0.75f, 0.1f, 0.75f); line(0.35f, 0.75f, 0.95f, 0.75f); break;
        case RailGlyph::Gear:      dl->AddCircle(c, 5.0f, col, 12, t); dot(0.0f, 0.0f, 1.8f); break;
        case RailGlyph::Log:       box(-0.6f, -0.75f, 0.6f, 0.75f, false); line(-0.25f, -0.2f, 0.3f, -0.2f);
                                   line(-0.25f, 0.2f, 0.3f, 0.2f); break;
        case RailGlyph::Upload:    line(0.0f, 0.75f, 0.0f, -0.55f); line(0.0f, -0.55f, -0.45f, -0.1f);
                                   line(0.0f, -0.55f, 0.45f, -0.1f); line(-0.8f, 0.85f, 0.8f, 0.85f); break;
        case RailGlyph::Key:       dl->AddCircle(ImVec2(c.x - 3.0f, c.y - 1.0f), 3.2f, col, 12, t);
                                   line(0.1f, 0.3f, 0.85f, 0.85f); line(0.55f, 0.55f, 0.85f, 0.25f); break;
        case RailGlyph::Info:      dl->AddCircle(c, 7.0f, col, 14, t); dot(0.0f, -0.3f, 1.3f);
                                   line(0.0f, 0.05f, 0.0f, 0.45f); break;
    }
}

// One labeled pill row in the Stage 22-2 rail: icon glyph on the left and the
// page label inside the same rounded rect. The whole pill is the hit target.
//
// "Frosted" look is layered alpha fills, not a blur (ImGui has no backdrop blur
// without a shader; a true blur is a post-ship item):
//   active -> accent @ 0.16 alpha fill, 1px accent @ 0.40 alpha border,
//             accent-darkened icon+label, 3px accent left indicator bar
//   hover  -> surface (white) @ 0.72 alpha fill, 1px border, text token
//   idle   -> transparent fill, no border, text_dim
// Disabled rows (manager-only entries for a cashier) draw in text_faint and
// never trigger a click; they are still rendered as pills so the role boundary
// is visible. Returns true when clicked.
bool rail_pill(RailGlyph glyph, const char* label, bool selected, float rail_inner_w,
               bool disabled = false) {
    const float w = rail_inner_w;
    const float h = ui::tok::rail_pill_h * ui::dpi_scale();
    const float rad = ui::tok::rail_pill_radius * ui::dpi_scale();
    ImGui::PushID(label);
    ImGui::BeginDisabled(disabled);
    ImGui::InvisibleButton("##railpill", ImVec2(w, h));
    ImGui::EndDisabled();
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked();
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ---- Pill glass ------------------------------------------------------
    ImU32 fill, border, txt, glyph_col;
    if (disabled) {
        fill = 0; border = 0;
        txt = glyph_col = ImGui::GetColorU32(ui::tok::text_faint);
    } else if (selected) {
        ImVec4 f = ui::tok::accent; f.w = 0.16f;
        ImVec4 bd = ui::tok::accent; bd.w = 0.40f;
        fill = ImGui::GetColorU32(f);
        border = ImGui::GetColorU32(bd);
        ImVec4 t = ui::tok::accent;
        t.x *= 0.72f; t.y *= 0.72f; t.z *= 0.72f;   // accent-darkened text
        txt = glyph_col = ImGui::GetColorU32(t);
    } else if (hovered) {
        ImVec4 f = ui::tok::card; f.w = 0.72f;
        fill = ImGui::GetColorU32(f);
        border = ImGui::GetColorU32(ui::tok::border);
        txt = glyph_col = ImGui::GetColorU32(ui::tok::text);
    } else {
        fill = 0; border = 0;
        txt = glyph_col = ImGui::GetColorU32(ui::tok::text_dim);
    }
    if (fill) dl->AddRectFilled(a, b, fill, rad);
    if (border) dl->AddRect(a, b, border, rad, 0, 1.0f);
    if (selected && !disabled) {
        // 3px accent indicator bar on the pill's left edge.
        dl->AddRectFilled(ImVec2(a.x + 1.0f, a.y + 7.0f),
                          ImVec2(a.x + 4.0f, b.y - 7.0f),
                          ImGui::GetColorU32(ui::tok::accent), 1.5f);
    }

    // ---- Glyph + label inside the pill ------------------------------------
    const float icon_cx = a.x + 14.0f * ui::dpi_scale() + ui::tok::rail_icon_w * ui::dpi_scale() * 0.5f;
    const float mid_y = (a.y + b.y) * 0.5f;
    draw_glyph(dl, glyph, ImVec2(icon_cx, mid_y), glyph_col);

    const float text_x = a.x + 14.0f * ui::dpi_scale() + ui::tok::rail_icon_w * ui::dpi_scale() + 10.0f * ui::dpi_scale();
    const float text_right = b.x - 10.0f;
    const float max_w = text_right - text_x;
    const ImVec2 ts = ImGui::CalcTextSize(label);
    const bool clipped = ts.x > max_w;
    if (clipped && max_w > 0.0f) {
        // Ellipsis: shrink the string until "…" fits.
        std::string short_lbl = label;
        while (!short_lbl.empty() &&
               ImGui::CalcTextSize((short_lbl + "\xE2\x80\xA6").c_str()).x > max_w)
            short_lbl.pop_back();
        short_lbl += "\xE2\x80\xA6";
        dl->PushClipRect(ImVec2(text_x, a.y), ImVec2(text_right, b.y), true);
        dl->AddText(ImVec2(text_x, mid_y - ts.y * 0.5f), txt, short_lbl.c_str());
        dl->PopClipRect();
        if (hovered) ImGui::SetTooltip("%s", label);
    } else {
        dl->AddText(ImVec2(text_x, mid_y - ts.y * 0.5f), txt, label);
    }
    ImGui::PopID();
    return clicked && !disabled;
}

void rail_group_divider() {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(p.x + 6.0f, p.y + ui::tok::space_sm),
                ImVec2(p.x + w - 6.0f, p.y + ui::tok::space_sm),
                ImGui::GetColorU32(ui::tok::divisor));
    ImGui::Dummy(ImVec2(w, ui::tok::space_md * 2.0f));
}
} // namespace

void App::draw_nav_rail() {
    const bool manager = is_manager();
    const float inner_w = ImGui::GetContentRegionAvail().x;

    // Brand mark ("P" tile) at the top of the rail.
    {
        const float sz = 36.0f;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float x = p.x + (inner_w - sz) * 0.5f;
        dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + sz, p.y + sz),
                          ImGui::GetColorU32(ui::tok::accent), ui::tok::round_md);
        const char* mark = "P";
        const ImVec2 ts = ImGui::CalcTextSize(mark);
        dl->AddText(ImVec2(x + (sz - ts.x) * 0.5f, p.y + (sz - ts.y) * 0.5f),
                    ImGui::GetColorU32(ui::tok::on_accent), mark);
        ImGui::Dummy(ImVec2(inner_w, sz));
        ImGui::Dummy(ImVec2(inner_w, ui::tok::space_md));
    }

    auto item = [&](RailGlyph g, const char* label, PageId p, bool disabled = false) {
        if (rail_pill(g, label, page_ == p, inner_w, disabled)) go_to(p);
    };

    // Entries grouped by divider; every original page/role entry is preserved.
    item(RailGlyph::Cart,  "Checkout",             PageId::Checkout);
    item(RailGlyph::Box,   "Electrical Inventory", PageId::Inventory);
    item(RailGlyph::Receipt, "Sales / Void",       PageId::SalesVoid);
    rail_group_divider();
    item(RailGlyph::Tag,   "Categories",           PageId::Categories);
    item(RailGlyph::Truck, "Suppliers",            PageId::Suppliers);
    rail_group_divider();
    item(RailGlyph::Wallet, "Payments",            PageId::Payments);
    item(RailGlyph::Coin,  "Expenses",             PageId::Expenses);
    item(RailGlyph::Bell,  "Due Reminders",        PageId::DueReminders);
    item(RailGlyph::User,  "Customers",            PageId::Customers);
    rail_group_divider();
    item(RailGlyph::Swap,  "Transfers",            PageId::Transfers);
    item(RailGlyph::Clipboard, "Purchase Orders",  PageId::PurchaseOrders);
    item(RailGlyph::Bill,  "Supplier Bills",       PageId::SupplierBills);
    rail_group_divider();
    item(RailGlyph::Chart, "Reports",              PageId::Reports);
    item(RailGlyph::Gauge, "Dashboard",            PageId::Dashboard);
    rail_group_divider();

    // Manager-only surfaces: shown but disabled for cashiers so the role
    // boundary is visible; the repositories enforce it regardless.
    item(RailGlyph::Users, "User Management",      PageId::UserManagement, !manager);
    item(RailGlyph::Gear,  "Settings",             PageId::Settings,       !manager);
    item(RailGlyph::Log,   "Activity Log",         PageId::ActivityLog,    !manager);
    item(RailGlyph::Upload,"Bulk Import",          PageId::BulkImport,     !manager);
    if (!manager) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok::text_faint);
        ImGui::TextUnformatted("Manager");
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Manager role required");
    }
    rail_group_divider();
    item(RailGlyph::Key,   "My Account",           PageId::MyAccount);
    item(RailGlyph::Info,  "About App",            PageId::About);
}

void App::draw_page(PageId page) {
    // B4: while a PIN change is required, the content pane is My Account and
    // nothing else — the rail is disabled, and this is the backstop if a page
    // is reached another way (e.g. a stale page id).
    if (pin_change_required()) {
        page = PageId::MyAccount;
    }

    // Cashier signed in must never land on a manager-only surface (e.g. the
    // page was active when a manager signed out and a cashier signed in).
    if (!is_manager()) {
        switch (page) {
            case PageId::UserManagement:
            case PageId::Settings:
            case PageId::ActivityLog:
            case PageId::BulkImport:
                // Also move the stored page, so sign_out() -> cashier login
                // never leaves a manager-only surface selected.
                if (page_ != PageId::Checkout) go_to(PageId::Checkout);
                page = PageId::Checkout;
                break;
            default:
                break;
        }
    }

    switch (page) {
        case PageId::Checkout:       draw_checkout_page(*this); break;
        case PageId::Inventory:      draw_inventory_page(*this); break;
        case PageId::SalesVoid:      draw_sales_page(*this); break;
        case PageId::Categories:     draw_categories_page(*this); break;
        case PageId::Suppliers:      draw_suppliers_page(*this); break;
        case PageId::Payments:       draw_payments_page(*this); break;
        case PageId::Expenses:       draw_expenses_page(*this); break;
        case PageId::DueReminders:   draw_due_reminders_page(*this); break;
        case PageId::Customers:      draw_customers_page(*this); break;
        case PageId::Transfers:      draw_transfers_page(*this); break;
        case PageId::PurchaseOrders: draw_purchase_orders_page(*this); break;
        case PageId::SupplierBills:  draw_supplier_bills_page(*this); break;
        case PageId::Reports:        draw_reports_page(*this); break;
        case PageId::Dashboard:      draw_dashboard_page(*this); break;
        case PageId::UserManagement: draw_users_page(*this); break;
        case PageId::Settings:       draw_settings_page(*this); break;
        case PageId::ActivityLog:    draw_activity_log_page(*this); break;
        case PageId::BulkImport:     draw_bulk_import_page(*this); break;
        case PageId::MyAccount:      draw_my_account_page(*this); break;
        case PageId::About:          draw_about_page(*this); break;
    }
}

// ---------------------------------------------------------------------------
// Session actions
// ---------------------------------------------------------------------------
void App::attempt_login() {
    login_error_.clear();
    const std::string user = trim(login_user_);
    const std::string pin  = login_pin_;
    if (user.empty() || pin.empty()) {
        login_error_ = "Username and PIN are required.";
        return;
    }

    auto u = users_.authenticate(user, pin);
    if (!u) {
        login_error_ = "Invalid username or PIN.";
        login_pin_[0] = '\0';
        return;
    }

    current_user_ = *u;
    try {
        users_.record_login(current_user_->id);   // audited USER_LOGIN + last_login_at
    } catch (const std::exception&) {
        // A failed login record must not block sign-in; the session is valid.
    }
    std::memset(login_pin_, 0, sizeof login_pin_);
    invalidate_catalog();

    // B4 (schema v17): the seeded admin must choose a PIN before doing anything.
    // Sign-in succeeds, but the session is pinned to My Account with the rail
    // disabled until change_own_pin() clears the flag. No silent skip.
    if (current_user_->must_change_pin) {
        page_ = PageId::MyAccount;
        account_message_ = "Choose a new PIN before using the till: the seeded "
                           "'1234' PIN is a known default.";
        account_error_ = true;
    }
}

void App::sign_out() {
    current_user_.reset();
    cart_.clear();
    search_results_.clear();
    receipt_text_.clear();
    checkout_message_.clear();
    inventory_message_.clear();
    sales_message_.clear();
    catalog_message_.clear();
    product_form_   = ProductForm{};
    category_form_  = CategoryForm{};
    supplier_form_  = SupplierForm{};
    categories_.clear();
    suppliers_.clear();
    lookup_dirty_ = true;
    login_pin_[0] = '\0';
}

// Resets every cached view that depends on the catalog.
void App::invalidate_catalog() {
    stock_dirty_ = dash_dirty_ = sales_dirty_ = true;
    payments_dirty_ = expenses_dirty_ = reminders_dirty_ = true;
    if (page_ == PageId::Reports) reports_dirty_ = true;
    lookup_dirty_ = true;
    inventory_selected_ = -1;
}

// Cached category/supplier lists and filter indexes for the pages. Reloaded
// after any catalog write so a rename shows up everywhere at once.
void App::refresh_catalog_lookups() {
    try {
        // Index 0 of each list is the "none / all" entry used by the combos.
        categories_ = categories_repo_.list(/*include_inactive=*/true);
        suppliers_  = suppliers_repo_.list(/*include_inactive=*/true);
        lookup_dirty_ = false;
    } catch (const std::exception& ex) {
        lookup_dirty_ = false;
        catalog_error_ = true;
        catalog_message_ = ex.what();
    }
    if (category_filter_ > static_cast<int>(categories_.size())) category_filter_ = 0;
    if (supplier_filter_ > static_cast<int>(suppliers_.size())) supplier_filter_ = 0;
    if (product_form_.category_index > static_cast<int>(categories_.size()))
        product_form_.category_index = 0;
    if (product_form_.supplier_index > static_cast<int>(suppliers_.size()))
        product_form_.supplier_index = 0;
}

// ---------------------------------------------------------------------------
// Checkout actions
// ---------------------------------------------------------------------------
void App::submit_code(const std::string& raw) {
    if (!current_user_) return;
    const std::string code = trim(raw);
    if (code.empty()) return;

    if (auto p = products_.find_by_barcode(code)) {
        add_to_cart(*p);
        barcode_buf_[0] = '\0';
        search_buf_[0] = '\0';
        return;
    }
    if (auto p = products_.find_by_sku(code)) {
        add_to_cart(*p);
        barcode_buf_[0] = '\0';
        search_buf_[0] = '\0';
        return;
    }

    // The assignment replaces any stale matches from a previous query.
    search_results_ = products_.search(code, 20);
    if (search_results_.empty()) {
        checkout_error_ = true;
        checkout_message_ = "No product matches '" + code + "'.";
    } else if (search_results_.size() == 1) {
        add_to_cart(search_results_.front());
        search_results_.clear();
        barcode_buf_[0] = '\0';
        search_buf_[0] = '\0';
    } else {
        checkout_error_ = false;
        checkout_message_ =
            std::to_string(search_results_.size()) + " matches — choose one below.";
    }
}

void App::add_to_cart(const pos::core::Product& p) {
    for (auto& l : cart_) {
        if (l.product_id == p.id) {
            ++l.quantity;
            checkout_error_ = false;
            checkout_message_ = "Added another " + p.name;
            return;
        }
    }
    CartLine l;
    l.product_id   = p.id;
    l.quantity     = 1;
    l.unit_price   = p.selling_price_cents;
    l.unit_cost    = p.cost_price_cents;
    l.tax_rate_bps = p.tax_rate_bps;
    l.sku          = p.sku;
    l.name         = p.name;
    if (const auto e = products_.find_electrical(p.id)) {
        l.unit_type = e->unit_type;
        l.brand     = e->brand;
    }
    cart_.push_back(l);

    checkout_error_ = false;
    checkout_message_ = "Added " + p.name;
}

// Stage 26.2: the refusal message mapping (see App.h). Every known repository
// refusal becomes a cashier-readable sentence; the raw string goes to the
// console log only, never to the UI. Unknown exceptions get the generic
// sentence.
std::string App::friendly_refusal(const std::string& raw,
                                  std::int64_t tendered_minor,
                                  const Totals& totals) {
    std::fprintf(stderr, "POS: checkout refusal: %s\n", raw.c_str());
    // Money in the messages uses the shop's currency label, read through the
    // same single read path as the receipts (ShopSettings, Stage 18a).
    pos::settings::ShopSettings shop(settings_repo_);
    const std::string sym = shop.currency_label();
    const auto money = [&sym](std::int64_t cents) {
        return pos::core::format_money(cents, sym);
    };
    if (raw.rfind("record_sale: insufficient cash tendered", 0) == 0) {
        const std::int64_t shortfall = totals.grand - tendered_minor;
        return "Tendered " + money(tendered_minor) +
               " — total " + money(totals.grand) +
               " — short " + money(shortfall < 0 ? 0 : shortfall) +
               ". The sale was not recorded.";
    }
    if (raw.find("insufficient stock for") != std::string::npos) {
        const std::string sku = raw.substr(raw.find("for ") + 4);
        std::string name = sku;
        for (const auto& l : cart_)
            if (l.sku == sku) { name = l.name; break; }
        return "Insufficient stock for " + name +
               " — the sale was not recorded. Check the stock in Inventory.";
    }
    if (raw.find("credit limit exceeded") != std::string::npos) {
        std::string name = "the customer";
        if (charge_customer_index_ > 0 &&
            charge_customer_index_ <= static_cast<int>(customer_rows_.size()))
            name = customer_rows_[charge_customer_index_ - 1].name;
        return "Credit limit exceeded for " + name +
               " — a manager must approve this credit sale.";
    }
    if (raw.find("customer is inactive") != std::string::npos) {
        std::string name = "the customer";
        if (charge_customer_index_ > 0 &&
            charge_customer_index_ <= static_cast<int>(customer_rows_.size()))
            name = customer_rows_[charge_customer_index_ - 1].name;
        return name + " is inactive — the sale was not recorded.";
    }
    if (raw.find("product not found or inactive") != std::string::npos)
        return "This product is inactive — the sale was not recorded.";
    if (raw.find("customer has no outstanding balance") != std::string::npos)
        return "The account has no outstanding balance to pay down.";
    if (raw.find("payment exceeds the balance") != std::string::npos)
        return "The payment exceeds the account balance.";
    if (raw.find("a reversal reason is required") != std::string::npos)
        return "A reason is required to reverse a payment.";
    return "Could not complete the sale — the sale was not recorded.";
}

// Stage 26.2: the type-ahead filter (see App.h). Display-only: it reads the
// in-memory stock cache that refresh_stock() fills (the same cache the
// quick-pick tiles use) — no repository call, no new read path.
std::vector<pos::db::ProductStock> App::checkout_typeahead(const std::string& query) const {
    std::vector<pos::db::ProductStock> out;
    if (query.empty()) return out;
    for (const auto& r : stock_rows_) {
        if (!r.product.is_active) continue;
        if (ui::contains_ci(r.product.name, query) ||
            ui::contains_ci(r.product.sku, query) ||
            ui::contains_ci(r.product.barcode, query))
            out.push_back(r);
        if (out.size() >= 8) break;  // a short list, not the whole catalog
    }
    return out;
}

void App::complete_sale() {
    if (!current_user_ || cart_.empty()) return;

    std::vector<std::int64_t> line_totals;
    // Stage 26.2: the discount is a KSh major-unit input; a malformed value is
    // refused here with a cashier-readable message (never a silent 0).
    const auto disc = ui::major_to_cents(discount_buf_);
    if (!disc) {
        checkout_error_ = true;
        checkout_message_ =
            "Enter the discount as KSh with up to two decimals, e.g. 5.50.";
        return;
    }
    const std::int64_t discount = std::max<std::int64_t>(0, *disc);
    const Totals totals = compute_totals(cart_, discount, &line_totals);

    pos::db::SaleInput in;
    in.cashier_id     = current_user_->id;
    // ON_ACCOUNT is the UI's charge-to-account tender; the row keeps a normal
    // stored tender_type ('CASH') and carries the customer in credit_customer_id.
    const bool on_account = tender_index_ == kTenderOnAccount;
    in.tender_type    = on_account ? "CASH" : kTenders[tender_index_];
    in.discount_total = discount;
    std::int64_t tendered_minor = 0;
    if (tender_index_ == 0) {
        // CASH: the tendered amount is a KSh major-unit input; a malformed
        // value is refused before it can reach the repository.
        const auto tend = ui::major_to_cents(tendered_buf_);
        if (!tend) {
            checkout_error_ = true;
            checkout_message_ =
                "Enter the amount tendered as KSh with up to two decimals, "
                "e.g. 5.50.";
            return;
        }
        tendered_minor = *tend;
    }
    in.tendered_amount = tendered_minor;
    if (on_account) {
        if (charge_customer_index_ <= 0 ||
            charge_customer_index_ > static_cast<int>(customer_rows_.size())) {
            checkout_error_ = true;
            checkout_message_ = "Choose the customer to charge the sale to.";
            return;
        }
        const auto& c = customer_rows_[charge_customer_index_ - 1];
        in.credit_customer_id = c.id;
        // Friendly early refusal; the repository re-checks inside the transaction.
        if (c.credit_limit_cents <= 0) {
            checkout_error_ = true;
            checkout_message_ = c.name + " has no credit (limit 0 means no credit allowed).";
            return;
        }
        if (c.balance_cents + totals.grand > c.credit_limit_cents) {
            checkout_error_ = true;
            checkout_message_ = "Credit limit exceeded for " + c.name + ".";
            return;
        }
    }
    for (const auto& l : cart_) {
        pos::db::SaleLineInput line;
        line.product_id = l.product_id;
        line.quantity   = l.quantity;
        in.lines.push_back(line);
    }

    // This arc runs a single till: the sale is booked against 'Main'.
    in.location_id = main_location_id();

    try {
        const pos::db::SaleOutput out = sales_.record_sale(in);

        // Build the printable receipt from the authoritative repository totals
        // and the per-line allocation used above (identical algorithm).
        pos::hardware::Receipt r;
        apply_shop_settings(r);   // shop name, header/footer, currency label
        r.receipt_no    = out.receipt_no;
        r.created_at    = now_iso();
        r.cashier       = current_user_->username;
        r.subtotal      = out.subtotal;
        r.discount_total = out.discount_total;
        r.tax_total     = out.tax_total;
        r.grand_total   = out.grand_total;
        // An on-account sale is labelled as such on its receipt; the stored tender
    // type is 'CASH' only because the schema has no credit tender.
    r.tender_type   = on_account ? "ON ACCOUNT" : in.tender_type;
        r.tendered      = in.tendered_amount;
        r.change_due    = out.change_due;
        for (std::size_t i = 0; i < cart_.size(); ++i) {
            const CartLine& l = cart_[i];
            pos::hardware::ReceiptLine rl;
            rl.sku        = l.sku;
            rl.name       = l.name;
            rl.quantity   = l.quantity;
            rl.unit_price = l.unit_price;
            rl.line_total = (i < line_totals.size()) ? line_totals[i]
                                                     : l.unit_price * l.quantity;
            r.lines.push_back(rl);
        }

        // Stage 20 Phase 3a: the PDF is built from the SAME Receipt, so the two
        // renderers share every number. The line tax rates are the cart's.
        for (const auto& l : cart_) r.line_tax_rates.push_back(l.tax_rate_bps);
        receipt_text_   = pos::hardware::format_receipt_text(r);
        receipt_escpos_ = pos::hardware::format_receipt_escpos(r);
        receipt_pdf_    = pos::hardware::format_receipt_pdf(r);
        receipt_file_stem_ = safe_file_stem(r.receipt_no);
        print_message_.clear();
        print_error_ = false;
        checkout_error_ = false;
        checkout_message_ = "Sale completed: " + out.receipt_no;

        // Stage 21: capture the post-sale panel from the committed sale BEFORE
        // the cart clears (display data only; every figure is the repository's).
        post_sale_ = PostSalePanel{};
        post_sale_.visible = true;
        post_sale_.sale_id = out.sale_id;
        post_sale_.receipt_no = out.receipt_no;
        post_sale_.created_at = r.created_at;
        post_sale_.cashier = current_user_->username;
        post_sale_.tender_type = r.tender_type;
        post_sale_.subtotal_cents = out.subtotal;
        post_sale_.discount_cents = out.discount_total;
        post_sale_.tax_cents = out.tax_total;
        post_sale_.grand_total_cents = out.grand_total;
        post_sale_.tendered_cents = in.tendered_amount;
        post_sale_.change_cents = out.change_due;
        for (std::size_t i = 0; i < cart_.size(); ++i) {
            const CartLine& l = cart_[i];
            PostSalePanel::Line pl;
            pl.sku = l.sku;
            pl.name = l.name;
            pl.unit = l.unit_type;
            pl.quantity = l.quantity;
            pl.unit_price_cents = l.unit_price;
            pl.line_total_cents = (i < line_totals.size()) ? line_totals[i]
                                                           : l.unit_price * l.quantity;
            post_sale_.lines.push_back(pl);
        }

        cart_.clear();
        search_results_.clear();
        discount_buf_[0] = '0';
        discount_buf_[1] = '\0';
        tendered_buf_[0] = '\0';
        stock_dirty_ = dash_dirty_ = sales_dirty_ = true;
    } catch (const std::exception& ex) {
        checkout_error_ = true;
        // Stage 26.2: known refusals become cashier-readable sentences; the raw
        // repository string is logged, never shown.
        checkout_message_ = friendly_refusal(ex.what(), tendered_minor, totals);
    }
}

App::Totals App::compute_totals(const std::vector<CartLine>& cart,
                                std::int64_t discount_total,
                                std::vector<std::int64_t>* line_totals) {
    Totals t;
    for (const auto& l : cart) t.subtotal += l.unit_price * l.quantity;

    if (discount_total < 0) discount_total = 0;
    if (discount_total > t.subtotal) discount_total = t.subtotal;
    t.discount = discount_total;

    std::int64_t allocated = 0;
    for (std::size_t i = 0; i < cart.size(); ++i) {
        std::int64_t d = 0;
        if (i + 1 == cart.size()) {
            d = discount_total - allocated;
        } else if (t.subtotal > 0) {
            d = (discount_total * (cart[i].unit_price * cart[i].quantity)) / t.subtotal;
            allocated += d;
        }
        const std::int64_t line_total = cart[i].unit_price * cart[i].quantity - d;
        t.tax += (line_total * cart[i].tax_rate_bps) / 10000;
        if (line_totals) line_totals->push_back(line_total);
    }

    t.grand = t.subtotal - t.discount + t.tax;
    return t;
}

// ---------------------------------------------------------------------------
// Inventory actions
// ---------------------------------------------------------------------------
void App::refresh_stock() {
    note_refresh();
    try {
        stock_rows_ = products_.list_with_stock(main_location_id());
        if (inventory_selected_ >= static_cast<int>(stock_rows_.size()))
            inventory_selected_ = -1;
        stock_dirty_ = false;
    } catch (const std::exception& ex) {
        stock_dirty_ = false;
        inventory_error_ = true;
        inventory_message_ = ex.what();
    }
}

bool App::apply_adjustment() {
    // Reasons must match the stock_movements convention.
    static const char* const kReasons[] = {"RESTOCK", "DAMAGE", "COUNT_CORRECTION", "RETURN"};
    if (!current_user_ || inventory_selected_ < 0 ||
        inventory_selected_ >= static_cast<int>(stock_rows_.size()))
        return false;

    const auto& row = stock_rows_[inventory_selected_];
    try {
        products_.adjust_stock(row.product.id, parse_i64(adjust_delta_),
                               kReasons[adjust_reason_index_],
                               adjust_reference_, current_user_->id,
                               main_location_id());
        inventory_error_ = false;
        inventory_message_ =
            "Adjusted " + row.product.sku + " by " + adjust_delta_ + ".";
        adjust_delta_[0] = '0';
        adjust_delta_[1] = '\0';
        adjust_reference_[0] = '\0';
        stock_dirty_ = dash_dirty_ = true;
        return true;
    } catch (const std::exception& ex) {
        inventory_error_ = true;
        inventory_message_ = ex.what();
        return false;
    }
}

// ---------------------------------------------------------------------------
// Electrical catalog actions
// ---------------------------------------------------------------------------
namespace {
void copy_buf(char* dest, std::size_t size, const std::string& value) {
    if (size == 0) return;
    const std::size_t n = std::min(value.size(), size - 1);
    std::memcpy(dest, value.data(), n);
    dest[n] = '\0';
}

int index_of_category(const std::vector<pos::db::Category>& list, std::int64_t id) {
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].id == id) return static_cast<int>(i) + 1;   // +1: slot 0 is "none"
    return 0;
}

int index_of_supplier(const std::vector<pos::db::Supplier>& list, std::int64_t id) {
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].id == id) return static_cast<int>(i) + 1;
    return 0;
}

std::int64_t category_id_at(const std::vector<pos::db::Category>& list, int index) {
    return (index >= 1 && index <= static_cast<int>(list.size())) ? list[index - 1].id : 0;
}

std::int64_t supplier_id_at(const std::vector<pos::db::Supplier>& list, int index) {
    return (index >= 1 && index <= static_cast<int>(list.size())) ? list[index - 1].id : 0;
}
} // namespace

void App::open_create_product() {
    if (lookup_dirty_) refresh_catalog_lookups();
    product_form_ = ProductForm{};
    product_form_.visible = true;
}

void App::open_edit_product(std::int64_t product_id) {
    if (lookup_dirty_) refresh_catalog_lookups();
    const auto p = products_.find_electrical(product_id);
    if (!p) {
        catalog_error_ = true;
        catalog_message_ = "Product not found.";
        return;
    }

    product_form_ = ProductForm{};
    product_form_.visible    = true;
    product_form_.editing_id = p->base.id;
    copy_buf(product_form_.sku, sizeof product_form_.sku, p->base.sku);
    copy_buf(product_form_.barcode, sizeof product_form_.barcode, p->base.barcode);
    copy_buf(product_form_.name, sizeof product_form_.name, p->base.name);
    copy_buf(product_form_.cost, sizeof product_form_.cost,
             std::to_string(p->base.cost_price_cents));
    copy_buf(product_form_.price, sizeof product_form_.price,
             std::to_string(p->base.selling_price_cents));
    copy_buf(product_form_.tax_bps, sizeof product_form_.tax_bps,
             std::to_string(p->base.tax_rate_bps));
    copy_buf(product_form_.reorder, sizeof product_form_.reorder,
             std::to_string(p->base.reorder_level));
    copy_buf(product_form_.voltage, sizeof product_form_.voltage, p->nominal_voltage);
    copy_buf(product_form_.wattage, sizeof product_form_.wattage, p->current_or_wattage);
    copy_buf(product_form_.brand, sizeof product_form_.brand, p->brand);
    product_form_.category_index = index_of_category(categories_, p->category_id);
    product_form_.supplier_index = index_of_supplier(suppliers_, p->supplier_id);
    product_form_.unit_type_index = 0;
    for (int i = 0; i < pos::core::kUnitTypeCount; ++i)
        if (p->unit_type == pos::core::kUnitTypes[i]) product_form_.unit_type_index = i;
}

void App::save_product() {
    if (!current_user_) return;

    pos::core::ElectricalProductInput in;
    in.sku                 = trim(product_form_.sku);
    in.barcode             = trim(product_form_.barcode);
    in.name                = trim(product_form_.name);
    in.cost_price_cents    = parse_i64(product_form_.cost);
    in.selling_price_cents = parse_i64(product_form_.price);
    in.tax_rate_bps        = parse_i64(product_form_.tax_bps);
    in.reorder_level       = parse_i64(product_form_.reorder);
    in.unit_type           = pos::core::kUnitTypes[product_form_.unit_type_index];
    in.nominal_voltage     = trim(product_form_.voltage);
    in.current_or_wattage  = trim(product_form_.wattage);
    in.brand               = trim(product_form_.brand);
    in.category_id         = category_id_at(categories_, product_form_.category_index);
    in.supplier_id         = supplier_id_at(suppliers_, product_form_.supplier_index);

    try {
        if (product_form_.editing_id == 0) {
            products_.create_electrical(current_user_->id, in,
                                        parse_i64(product_form_.opening_stock));
            catalog_message_ = "Created product " + in.sku + ".";
        } else {
            products_.update_electrical(current_user_->id, product_form_.editing_id, in);
            catalog_message_ = "Updated product " + in.sku + ".";
        }
        catalog_error_ = false;
        product_form_.visible = false;
        invalidate_catalog();
    } catch (const std::exception& ex) {
        catalog_error_ = true;
        catalog_message_ = ex.what();
        product_form_.error = ex.what();
    }
}

void App::open_create_category() {
    category_form_ = CategoryForm{};
    category_form_.visible = true;
}

void App::open_edit_category(std::int64_t category_id) {
    const auto c = categories_repo_.find_by_id(category_id);
    if (!c) return;
    category_form_ = CategoryForm{};
    category_form_.visible    = true;
    category_form_.editing_id = c->id;
    copy_buf(category_form_.name, sizeof category_form_.name, c->name);
    copy_buf(category_form_.description, sizeof category_form_.description, c->description);
}

void App::save_category() {
    if (!current_user_) return;
    const std::string name = trim(category_form_.name);
    const std::string desc = trim(category_form_.description);
    try {
        if (category_form_.editing_id == 0) {
            categories_repo_.create(current_user_->id, name, desc);
            catalog_message_ = "Created category " + name + ".";
        } else {
            categories_repo_.update(current_user_->id, category_form_.editing_id, name, desc);
            catalog_message_ = "Updated category " + name + ".";
        }
        catalog_error_ = false;
        category_form_.visible = false;
        invalidate_catalog();
    } catch (const std::exception& ex) {
        catalog_error_ = true;
        catalog_message_ = ex.what();
        category_form_.error = ex.what();
    }
}

void App::set_category_active(std::int64_t category_id, bool active) {
    if (!current_user_) return;
    try {
        categories_repo_.set_active(current_user_->id, category_id, active);
        catalog_error_ = false;
        catalog_message_ = std::string("Category ") + (active ? "activated." : "deactivated.");
        invalidate_catalog();
    } catch (const std::exception& ex) {
        catalog_error_ = true;
        catalog_message_ = ex.what();
    }
}

void App::set_product_active(std::int64_t product_id, bool active) {
    if (!current_user_) return;
    try {
        products_.set_active(current_user_->id, product_id, active);
        inventory_error_ = false;
        inventory_message_ = std::string("Product ") + (active ? "activated." : "deactivated.");
        stock_dirty_ = dash_dirty_ = true;
    } catch (const std::exception& ex) {
        inventory_error_ = true;
        inventory_message_ = ex.what();
    }
}

void App::open_create_supplier() {
    supplier_form_ = SupplierForm{};
    supplier_form_.visible = true;
}

void App::open_edit_supplier(std::int64_t supplier_id) {
    const auto s = suppliers_repo_.find_by_id(supplier_id);
    if (!s) return;
    supplier_form_ = SupplierForm{};
    supplier_form_.visible    = true;
    supplier_form_.editing_id = s->id;
    copy_buf(supplier_form_.name, sizeof supplier_form_.name, s->name);
    copy_buf(supplier_form_.phone, sizeof supplier_form_.phone, s->phone);
    copy_buf(supplier_form_.contact, sizeof supplier_form_.contact, s->contact_person);
    copy_buf(supplier_form_.terms, sizeof supplier_form_.terms,
             std::to_string(s->payment_terms_days));
    copy_buf(supplier_form_.notes, sizeof supplier_form_.notes, s->notes);
}

void App::save_supplier() {
    if (!current_user_) return;
    pos::db::SupplierInput in;
    in.name                = trim(supplier_form_.name);
    in.phone               = trim(supplier_form_.phone);
    in.contact_person      = trim(supplier_form_.contact);
    in.notes               = trim(supplier_form_.notes);
    in.payment_terms_days  = parse_i64(supplier_form_.terms);
    try {
        if (supplier_form_.editing_id == 0) {
            suppliers_repo_.create(current_user_->id, in);
            catalog_message_ = "Created supplier " + in.name + ".";
        } else {
            suppliers_repo_.update(current_user_->id, supplier_form_.editing_id, in);
            catalog_message_ = "Updated supplier " + in.name + ".";
        }
        catalog_error_ = false;
        supplier_form_.visible = false;
        invalidate_catalog();
    } catch (const std::exception& ex) {
        catalog_error_ = true;
        catalog_message_ = ex.what();
        supplier_form_.error = ex.what();
    }
}

void App::set_supplier_active(std::int64_t supplier_id, bool active) {
    if (!current_user_) return;
    try {
        suppliers_repo_.set_active(current_user_->id, supplier_id, active);
        catalog_error_ = false;
        catalog_message_ = std::string("Supplier ") + (active ? "activated." : "deactivated.");
        invalidate_catalog();
    } catch (const std::exception& ex) {
        catalog_error_ = true;
        catalog_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Dashboard actions
// ---------------------------------------------------------------------------
namespace {
// Stage 20 business-day boundary: the ISO date that is `delta_days` away from
// `date` (negative = earlier), computed on the calendar date so a DST or month
// boundary is never an 86400-second subtraction — the same rule as
// pos::core::business_date_offset, anchored at a given date instead of "today".
// Analytics display only.
std::string business_date_shift(const std::string& date, int delta_days) {
    int y = 0, m = 0, day = 0;
    if (std::sscanf(date.c_str(), "%d-%d-%d", &y, &m, &day) != 3) return date;
    std::tm t{};
    t.tm_year = y - 1900;
    t.tm_mon  = m - 1;
    t.tm_mday = day + delta_days;
    const std::time_t tt = _mkgmtime(&t);
    std::tm out{};
#ifdef _WIN32
    gmtime_s(&out, &tt);
#else
    gmtime_r(&tt, &out);
#endif
    char buf[16];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", &out);
    return buf;
}
} // namespace

void App::refresh_dashboard() {
    note_refresh();
    try {
        dash_summary_    = reports_.daily_summary(dash_date_);
        dash_receipts_   = reports_.day_receipts(dash_date_);   // net receipts from the payments ledger
        dash_credit_     = reports_.credit_sales_summary(dash_date_);   // on-account figure
        dash_tenders_    = reports_.tender_breakdown(dash_date_);
        dash_low_stock_  = reports_.low_stock(
            pos::settings::ShopSettings(settings_repo_).low_stock_threshold());
        dash_top_items_  = reports_.top_items(dash_date_, 5);

        // ---- Stage 21 read-only analytics ------------------------------------
        // Each day goes through the existing single-day reports_.daily_summary()
        // call, which resolves the Stage 20 business-timezone window — the same
        // boundary the single-day path uses. No new repository methods, no writes.
        const std::string yest = business_date_shift(dash_date_, -1);
        dash_yesterday_   = reports_.daily_summary(yest);
        dash_has_yest_    = true;

        // Trailing window (14 business days ending on dash_date_), oldest -> newest.
        constexpr int kWindowDays = 14;
        dash_window_.clear();
        dash_window_.reserve(kWindowDays);
        const std::string from = business_date_shift(dash_date_, -(kWindowDays - 1));
        dash_window_from_ = from;
        for (int i = kWindowDays - 1; i >= 0; --i) {
            const std::string day = business_date_shift(dash_date_, -i);
            dash_window_.push_back(reports_.daily_summary(day));
        }
        // Day before the window start: trend baseline for the first point.
        dash_prior_     = reports_.daily_summary(business_date_shift(from, -1));
        dash_has_prior_ = true;

        // Latest day in the window that recorded sales (for the "last sale" delta).
        dash_window_last_.clear();
        dash_window_last_sum_ = pos::db::DailySummary{};
        for (int i = kWindowDays - 1; i >= 0; --i) {
            const auto& s = dash_window_[static_cast<std::size_t>(i)];
            if (s.transaction_count > 0) {
                dash_window_last_sum_ = s;
                dash_window_last_ = business_date_shift(dash_date_, -i);
                break;
            }
        }
        // Window receipts: the range query the Reports page already uses.
        dash_window_receipts_ = reports_.day_receipts_range(from, dash_date_);
        dash_window_tenders_  = reports_.tender_breakdown_range(from, dash_date_);

        // Recent sales for the status-dot list (VOIDED included).
        dash_recent_sales_ = sales_.list_sales(dash_date_, 8);

        dash_dirty_      = false;
    } catch (const std::exception& ex) {
        dash_dirty_ = false;
        dash_error_ = true;
        dash_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Sales / void actions
// ---------------------------------------------------------------------------
void App::refresh_sales() {
    note_refresh();
    try {
        sale_rows_ = sales_.list_sales(sales_date_, 200);
        if (sale_selected_ >= static_cast<int>(sale_rows_.size()))
            sale_selected_ = -1;
        sales_dirty_ = false;
    } catch (const std::exception& ex) {
        sales_dirty_ = false;
        sales_error_ = true;
        sales_message_ = ex.what();
    }
}

void App::load_selected_sale_lines() {
    if (sale_selected_ >= 0 && sale_selected_ < static_cast<int>(sale_rows_.size())) {
        const std::int64_t id = sale_rows_[sale_selected_].sale_id;
        if (lines_for_sale_ != id) {
            selected_sale_lines_ = sales_.sale_lines(id);
            lines_for_sale_ = id;
        }
    } else {
        selected_sale_lines_.clear();
        lines_for_sale_ = -1;
    }
}

void App::void_selected_sale() {
    if (!current_user_ || sale_selected_ < 0 ||
        sale_selected_ >= static_cast<int>(sale_rows_.size()))
        return;

    const std::string reason = trim(void_reason_);
    if (reason.empty()) {
        sales_error_ = true;
        sales_message_ = "A void reason is required.";
        return;
    }

    try {
        const auto& s = sale_rows_[sale_selected_];
        sales_.void_sale(s.sale_id, current_user_->id, reason);
        sales_error_ = false;
        sales_message_ = "Sale " + s.receipt_no + " voided; stock restored.";
        void_reason_[0] = '\0';
        sales_dirty_ = stock_dirty_ = dash_dirty_ = true;
        lines_for_sale_ = -1;
    } catch (const std::exception& ex) {
        sales_error_ = true;
        sales_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Stage 14: confirmations
// ---------------------------------------------------------------------------
void App::request_deactivate(DeactivateTarget target, std::int64_t id,
                             const std::string& label) {
    deactivate_target_    = target;
    deactivate_target_id_ = id;
    const char* noun = target == DeactivateTarget::Product    ? "product"
                       : target == DeactivateTarget::Category ? "category"
                       : target == DeactivateTarget::Supplier ? "supplier"
                                                              : "user";
    confirm_deactivate_.open(std::string("Deactivate ") + noun + " \"" + label + "\"?",
                             std::string("The ") + noun +
                                 " stops being offered for new work. History is kept and it "
                                 "can be reactivated.",
                             "Deactivate");
}

// 19a: the confirmation for Inventory > Apply adjustment. It names the product,
// the delta and the reason, and captures the product id so the write cannot be
// retargeted by a selection change behind the modal. apply_adjustment() is
// called from draw_confirmations() only after this dialog is answered Yes.
void App::request_adjustment_confirmation() {
    if (!current_user_ || inventory_selected_ < 0 ||
        inventory_selected_ >= static_cast<int>(stock_rows_.size()))
        return;
    static const char* const kReasons[] = {"RESTOCK", "DAMAGE", "COUNT_CORRECTION", "RETURN"};
    const auto& row = stock_rows_[inventory_selected_];
    confirm_adjust_product_id_ = row.product.id;
    const int reason_i = (adjust_reason_index_ >= 0 && adjust_reason_index_ < 4)
                             ? adjust_reason_index_
                             : 0;
    const std::string reference = trim(adjust_reference_);

    std::string detail = "Product " + row.product.sku + " (" + row.product.name + ")\n" +
                         "Delta: " + (adjust_delta_[0] ? adjust_delta_ : "0") + "\n" +
                         "Reason: " + kReasons[reason_i];
    if (!reference.empty()) detail += "\nReference: " + reference;
    confirm_adjust_.open("Apply stock adjustment?", std::move(detail), "Apply adjustment");
}

// Every confirmation modal lives here so the shell draws them once, outside the
// page child. Each dialog returns true for exactly one frame on "Yes".
void App::draw_confirmations() {
    // 19a: each dialog answers through its own seam (ConfirmDialog::wait), so a
    // test can stub one dialog without touching the others. Production leaves
    // every `answer` unset and gets draw().
    if (confirm_adjust_.wait()) {
        // Write to the product captured when the dialog opened, not the current
        // selection: a selection change behind the modal cannot retarget it.
        int target = -1;
        for (std::size_t i = 0; i < stock_rows_.size(); ++i)
            if (stock_rows_[i].product.id == confirm_adjust_product_id_) {
                target = static_cast<int>(i);
                break;
            }
        if (target >= 0) {
            const int saved = inventory_selected_;
            inventory_selected_ = target;
            apply_adjustment();
            inventory_selected_ = saved;
        }
    }

    if (confirm_deactivate_.wait()) {
        const std::int64_t id = deactivate_target_id_;
        switch (deactivate_target_) {
            case DeactivateTarget::Product:  set_product_active(id, false); break;
            case DeactivateTarget::Category: set_category_active(id, false); break;
            case DeactivateTarget::Supplier: set_supplier_active(id, false); break;
            case DeactivateTarget::User:     set_user_active(id, false); break;
            case DeactivateTarget::None:     break;
        }
        deactivate_target_ = DeactivateTarget::None;
    }

    if (confirm_void_.wait()) void_selected_sale();
    if (confirm_reverse_.wait()) reverse_selected_payment();
    if (confirm_reverse_customer_.wait()) reverse_customer_payment();
    if (confirm_receive_po_.wait()) receive_purchase_order();
    if (confirm_cancel_po_.wait()) cancel_purchase_order();
    if (confirm_reverse_bill_.wait()) reverse_supplier_bill_payment();
}

// ---------------------------------------------------------------------------
// Stage 14: reprints, reminder preselect, range filters, CSV sample
// ---------------------------------------------------------------------------
void App::print_receipt_for_sale(std::int64_t sale_id) {
    try {
        const auto r = sales_.receipt_for_sale(sale_id);
        if (!r) {
            sales_error_ = true;
            sales_message_ = "Sale not found.";
            return;
        }

        // Build the receipt from the ledger, not from the in-session checkout.
        pos::hardware::Receipt receipt;
        apply_shop_settings(receipt);   // shop name, header/footer, currency label
        receipt.receipt_no     = r->receipt_no;
        receipt.created_at     = r->created_at;
        receipt.cashier        = r->cashier;
        receipt.subtotal       = r->subtotal_cents;
        receipt.discount_total = r->discount_total_cents;
        receipt.tax_total      = r->tax_total_cents;
        receipt.grand_total    = r->grand_total_cents;
        receipt.tender_type    = r->tender_type;
        receipt.tendered       = r->tendered_amount_cents;
        receipt.change_due     = r->change_due_cents;
        for (const auto& l : r->lines) {
            receipt.lines.push_back({l.sku, l.name, l.quantity, l.unit_price_cents,
                                     l.line_total_cents});
            receipt.line_tax_rates.push_back(l.tax_rate_bps);
        }

        sales_receipt_for_   = r->receipt_no;
        sales_receipt_text_  = pos::hardware::format_receipt_text(receipt);
        sales_receipt_escpos_ = pos::hardware::format_receipt_escpos(receipt);
        receipt_pdf_         = pos::hardware::format_receipt_pdf(receipt);
        receipt_file_stem_ = safe_file_stem(r->receipt_no);
        sales_error_ = false;
        sales_message_ = (r->status == "VOIDED" ? "VOIDED reprint ready for " : "Reprint ready for ") +
                         r->receipt_no + ".";
        print_message_.clear();
        print_error_   = false;
    } catch (const std::exception& ex) {
        sales_error_ = true;
        sales_message_ = ex.what();
    }
}

void App::open_record_payment_for_reminder(std::int64_t reminder_id) {
    open_record_payment();   // loads the open-reminder combo
    pay_direction_index_ = 0;
    pay_prefill_reminder_id_ = reminder_id;
    // Select the reminder's slot in the combo (slot 0 is "unlinked").
    for (std::size_t i = 0; i < pay_open_reminders_.size(); ++i) {
        if (pay_open_reminders_[i].id == reminder_id) {
            pay_reminder_index_ = static_cast<int>(i) + 1;
            break;
        }
    }
}

void App::set_expense_range_today() {
    exp_range_index_ = 1;
    std::snprintf(exp_from_, sizeof exp_from_, "%s", today_iso().c_str());
    std::snprintf(exp_to_, sizeof exp_to_, "%s", today_iso().c_str());
    expenses_dirty_ = true;
}

void App::set_expense_range_month() {
    // First day of the current UTC month through today, inclusive.
    const std::string today = today_iso();   // YYYY-MM-DD
    exp_range_index_ = 2;
    std::snprintf(exp_from_, sizeof exp_from_, "%.7s01", today.c_str());
    std::snprintf(exp_to_, sizeof exp_to_, "%s", today.c_str());
    expenses_dirty_ = true;
}

// ---------------------------------------------------------------------------
// Stage 17c: supplier bills
// ---------------------------------------------------------------------------
void App::refresh_supplier_bills() {
    note_refresh();
    try {
        bill_rows_ = supplier_bills_repo_.list(/*include_cancelled=*/false, 200);
        // All SUPPLIER_BILL_PAYMENT reversals on the list's day range is not what
        // the page needs; it shows each bill's own payments, so the per-payment
        // reversals are loaded for the selected bill only.
        bill_reversals_.clear();
        if (bill_selected_id_ > 0) {
            for (const auto& p : supplier_bills_repo_.find_by_id(bill_selected_id_)->payment_rows) {
                const auto rows = reversals_repo_.list_for(pos::db::reversal::kSupplierBillPayment, p.id);
                bill_reversals_.insert(bill_reversals_.end(), rows.begin(), rows.end());
            }
        }
        bills_error_ = false;
        bills_dirty_ = false;
    } catch (const std::exception& ex) {
        bills_dirty_ = false;
        bills_error_ = true;
        bills_message_ = ex.what();
    }
}

void App::select_supplier_bill(std::int64_t bill_id) {
    bill_selected_id_ = bill_id;
    bill_reverse_payment_id_ = 0;
    refresh_supplier_bills();
}

void App::create_supplier_bill() {
    if (!current_user_) return;
    try {
        if (bill_supplier_index_ <= 0 ||
            bill_supplier_index_ > static_cast<int>(suppliers_.size()))
            throw std::invalid_argument("Choose a supplier.");
        pos::db::SupplierBillInput in;
        in.supplier_id        = suppliers_[bill_supplier_index_ - 1].id;
        in.total_amount_cents = parse_i64(bill_total_);
        in.bill_date          = trim(bill_date_);
        in.due_date           = trim(bill_due_date_);
        in.reference          = trim(bill_reference_);
        const std::int64_t id = supplier_bills_repo_.create(current_user_->id, in);
        bills_message_ = "Bill #" + std::to_string(id) + " created.";
        bills_error_ = false;
        bill_selected_id_ = id;
        bills_dirty_ = true;
    } catch (const std::exception& ex) {
        bills_error_ = true;
        bills_message_ = ex.what();
    }
}

void App::pay_supplier_bill() {
    if (!current_user_ || bill_selected_id_ <= 0) return;
    try {
        supplier_bills_repo_.pay(current_user_->id, bill_selected_id_, parse_i64(bill_pay_amount_),
                                 pos::db::kPaymentMethods[bill_pay_method_index_],
                                 trim(bill_pay_ref_));
        bills_message_ = "Payment recorded against the bill.";
        bills_error_ = false;
        bill_pay_amount_[0] = '\0';
        bill_pay_ref_[0] = '\0';
        bills_dirty_ = dash_dirty_ = true;
    } catch (const std::exception& ex) {
        bills_error_ = true;
        bills_message_ = ex.what();
    }
}

void App::reverse_supplier_bill_payment() {
    if (!current_user_ || bill_reverse_payment_id_ <= 0) return;
    try {
        supplier_bills_repo_.reverse_payment(current_user_->id, bill_reverse_payment_id_,
                                             parse_i64(bill_reverse_amount_),
                                             trim(bill_reverse_reason_));
        bills_message_ = "Supplier bill payment reversed.";
        bills_error_ = false;
        bill_reverse_payment_id_ = 0;
        bill_reverse_amount_[0] = '\0';
        bill_reverse_reason_[0] = '\0';
        bills_dirty_ = dash_dirty_ = true;
    } catch (const std::exception& ex) {
        bills_error_ = true;
        bills_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Stage 17b: purchase orders
// ---------------------------------------------------------------------------
void App::refresh_purchase_orders() {
    note_refresh();
    try {
        po_rows_ = purchase_orders_repo_.list(200);
        if (stock_dirty_) stock_rows_ = products_.list_with_stock(main_location_id());
        po_error_ = false;
        po_dirty_ = false;
    } catch (const std::exception& ex) {
        po_dirty_ = false;
        po_error_ = true;
        po_message_ = ex.what();
    }
}

void App::select_purchase_order(std::int64_t po_id) {
    po_selected_id_ = po_id;
}

void App::create_purchase_order() {
    if (!current_user_) return;
    try {
        if (po_supplier_index_ <= 0 || po_supplier_index_ > static_cast<int>(suppliers_.size()))
            throw std::invalid_argument("Choose a supplier.");
        if (po_product_index_ <= 0 ||
            po_product_index_ > static_cast<int>(stock_rows_.size()))
            throw std::invalid_argument("Choose a product.");

        std::vector<pos::db::PurchaseOrderLineInput> lines;
        lines.push_back({stock_rows_[po_product_index_ - 1].product.id,
                         parse_i64(po_qty_), parse_i64(po_cost_)});
        const std::int64_t id = purchase_orders_repo_.create(
            current_user_->id, suppliers_[po_supplier_index_ - 1].id, lines,
            trim(po_reference_));
        po_message_ = "Purchase order #" + std::to_string(id) + " created as DRAFT.";
        po_error_ = false;
        po_selected_id_ = id;
        po_dirty_ = true;
    } catch (const std::exception& ex) {
        po_error_ = true;
        po_message_ = ex.what();
    }
}

void App::send_purchase_order() {
    if (!current_user_ || po_selected_id_ <= 0) return;
    try {
        purchase_orders_repo_.send(current_user_->id, po_selected_id_);
        po_message_ = "Purchase order sent.";
        po_error_ = false;
        po_dirty_ = true;
    } catch (const std::exception& ex) {
        po_error_ = true;
        po_message_ = ex.what();
    }
}

void App::receive_purchase_order() {
    if (!current_user_ || po_selected_id_ <= 0) return;
    try {
        // Receiving is Main-only: no location selector on this page.
        purchase_orders_repo_.receive(current_user_->id, po_selected_id_, main_location_id());
        po_message_ = "Purchase order received at Main; stock updated.";
        po_error_ = false;
        stock_dirty_ = dash_dirty_ = po_dirty_ = true;
    } catch (const std::exception& ex) {
        po_error_ = true;
        po_message_ = ex.what();
    }
}

void App::cancel_purchase_order() {
    if (!current_user_ || po_selected_id_ <= 0) return;
    try {
        purchase_orders_repo_.cancel(current_user_->id, po_selected_id_);
        po_message_ = "Purchase order cancelled.";
        po_error_ = false;
        po_dirty_ = true;
    } catch (const std::exception& ex) {
        po_error_ = true;
        po_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Stage 17a: transfers
// ---------------------------------------------------------------------------
void App::refresh_transfers() {
    note_refresh();
    try {
        transfer_locations_ = pos::db::LocationRepository(db_).list(/*include_inactive=*/false);
        transfer_rows_      = transfers_repo_.list(200);
        // The product list offers only products with stock to move.
        if (stock_dirty_) stock_rows_ = products_.list_with_stock(main_location_id());
        transfers_error_ = false;
        transfers_dirty_ = false;
    } catch (const std::exception& ex) {
        transfers_dirty_ = false;
        transfers_error_ = true;
        transfers_message_ = ex.what();
    }
}

void App::submit_transfer() {
    if (!current_user_) return;
    try {
        if (transfer_product_index_ <= 0 ||
            transfer_product_index_ > static_cast<int>(stock_rows_.size()))
            throw std::invalid_argument("Pick a product to transfer.");
        if (transfer_from_index_ <= 0 || transfer_to_index_ <= 0)
            throw std::invalid_argument("Choose the source and destination locations.");

        const auto& from = transfer_locations_[transfer_from_index_ - 1];
        const auto& to   = transfer_locations_[transfer_to_index_ - 1];
        std::vector<pos::db::TransferLine> lines;
        lines.push_back({stock_rows_[transfer_product_index_ - 1].product.id,
                         parse_i64(transfer_qty_)});

        const std::int64_t id = transfers_repo_.create_transfer(
            current_user_->id, from.id, to.id, lines, trim(transfer_reference_));
        transfers_message_ = "Transfer #" + std::to_string(id) + " recorded: " + from.name +
                             " → " + to.name + ".";
        transfers_error_ = false;
        stock_dirty_ = dash_dirty_ = transfers_dirty_ = true;
    } catch (const std::exception& ex) {
        transfers_error_ = true;
        transfers_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Stage 16: customers
// ---------------------------------------------------------------------------
void App::refresh_customers() {
    note_refresh();
    try {
        customer_rows_ = customers_repo_.list(/*include_inactive=*/true);
        if (customer_selected_id_ > 0) {
            customer_ledger_ = customers_repo_.ledger(customer_selected_id_, 500);
            customer_balance_cents_ = customers_repo_.balance_of(customer_selected_id_);
        }
        customers_error_ = false;
        customers_dirty_ = false;
    } catch (const std::exception& ex) {
        customers_dirty_ = false;
        customers_error_ = true;
        customers_message_ = ex.what();
    }
}

void App::select_customer(std::int64_t customer_id) {
    customer_selected_id_ = customer_id;
    cust_reverse_ledger_id_ = 0;
    try {
        customer_ledger_ = customers_repo_.ledger(customer_id, 500);
        customer_balance_cents_ = customers_repo_.balance_of(customer_id);
    } catch (const std::exception& ex) {
        customers_error_ = true;
        customers_message_ = ex.what();
    }
}

void App::clear_customer_form() {
    customer_form_id_ = 0;
    cust_name_[0] = '\0';
    cust_phone_[0] = '\0';
    cust_notes_[0] = '\0';
    cust_limit_buf_[0] = '\0';
    customers_message_.clear();
    customers_error_ = false;
}

void App::open_edit_customer(std::int64_t customer_id) {
    for (const auto& c : customer_rows_) {
        if (c.id != customer_id) continue;
        customer_form_id_ = c.id;
        copy_buf(cust_name_, sizeof cust_name_, c.name);
        copy_buf(cust_phone_, sizeof cust_phone_, c.phone);
        copy_buf(cust_notes_, sizeof cust_notes_, c.notes);
        copy_buf(cust_limit_buf_, sizeof cust_limit_buf_,
                 ui::cents_to_major(c.credit_limit_cents));
        return;
    }
}

void App::save_customer() {
    if (!current_user_) return;
    pos::db::CustomerInput in;
    in.name               = trim(cust_name_);
    in.phone              = trim(cust_phone_);
    in.notes              = trim(cust_notes_);
    // Stage 26.2: the credit limit is a KSh major-unit input (0 = no credit).
    const auto limit = ui::major_to_cents(cust_limit_buf_);
    if (!limit) {
        customers_error_ = true;
        customers_message_ =
            "Enter the credit limit as KSh with up to two decimals, e.g. 5.50 "
            "(0 = no credit).";
        return;
    }
    in.credit_limit_cents = *limit;
    try {
        if (customer_form_id_ == 0) {
            const std::int64_t id = customers_repo_.create(current_user_->id, in);
            customers_message_ = "Created customer " + in.name + ".";
            customer_selected_id_ = id;
        } else {
            customers_repo_.update(current_user_->id, customer_form_id_, in);
            customers_message_ = "Updated customer " + in.name + ".";
        }
        customers_error_ = false;
        clear_customer_form();
        refresh_customers();
    } catch (const std::exception& ex) {
        customers_error_ = true;
        customers_message_ = ex.what();
    }
}

void App::record_customer_payment() {
    if (!current_user_ || customer_selected_id_ <= 0) return;
    // Stage 26.2: the payment amount is a KSh major-unit input. A malformed
    // value is refused here; an amount above the balance is clamped to it so
    // the repository's "payment exceeds the balance" refusal never reaches the
    // cashier raw.
    const auto amount = ui::major_to_cents(cust_pay_amount_);
    if (!amount || *amount <= 0) {
        customers_error_ = true;
        customers_message_ =
            "Enter the payment amount as KSh with up to two decimals, e.g. 5.50.";
        return;
    }
    std::int64_t minor = *amount;
    if (minor > customer_balance_cents_) minor = customer_balance_cents_;
    try {
        customers_repo_.record_payment(current_user_->id, customer_selected_id_,
                                       minor,
                                       pos::db::kPaymentMethods[cust_pay_method_index_],
                                       trim(cust_pay_ref_));
        customers_message_ = "Payment recorded against the account.";
        customers_error_ = false;
        cust_pay_amount_[0] = '\0';
        cust_pay_ref_[0] = '\0';
        customers_dirty_ = payments_dirty_ = dash_dirty_ = true;
        select_customer(customer_selected_id_);
    } catch (const std::exception& ex) {
        customers_error_ = true;
        customers_message_ = ex.what();
    }
}

void App::reverse_customer_payment() {
    if (!current_user_ || cust_reverse_ledger_id_ <= 0) return;
    // Stage 26.2: the reversal amount is a KSh major-unit input.
    const auto rev = ui::major_to_cents(cust_reverse_amount_);
    if (!rev || *rev <= 0) {
        customers_error_ = true;
        customers_message_ =
            "Enter the reversal amount as KSh with up to two decimals, e.g. 5.50.";
        return;
    }
    const std::int64_t reverse_minor = *rev;
    try {
        customers_repo_.reverse_payment(current_user_->id, cust_reverse_ledger_id_,
                                        reverse_minor,
                                        trim(cust_reverse_reason_));
        customers_message_ = "Customer payment reversed.";
        customers_error_ = false;
        cust_reverse_amount_[0] = '\0';
        cust_reverse_reason_[0] = '\0';
        customers_dirty_ = payments_dirty_ = dash_dirty_ = true;
        select_customer(customer_selected_id_);
    } catch (const std::exception& ex) {
        customers_error_ = true;
        customers_message_ = ex.what();
    }
}

std::int64_t App::payment_reversed_cents(std::int64_t payment_id) const {
    // Reversals are cumulative across days, so total them for the payment, not
    // only the ones listed for the current day.
    return reversals_repo_.reversed_total(pos::db::reversal::kPayment, payment_id);
}

// Stage 15: reverse up to the remaining balance of the selected payment. The
// selected row is kept from the Payments page; the reason comes from pay_reason_.
void App::reverse_selected_payment() {
    if (!current_user_) return;
    pay_reversal_error_ = false;
    pay_reversal_message_.clear();

    const std::int64_t payment_id = pay_reversal_selected_id_;
    if (payment_id <= 0) {
        pay_reversal_error_ = true;
        pay_reversal_message_ = "Select a payment to reverse.";
        return;
    }
    const std::string reason = trim(pay_reason_);
    if (reason.empty()) {
        pay_reversal_error_ = true;
        pay_reversal_message_ = "A reversal reason is required.";
        return;
    }
    // Default the amount to everything still outstanding.
    pos::db::Payment remaining_payment;
    for (const auto& p : payment_rows_) if (p.id == payment_id) remaining_payment = p;
    const std::int64_t remaining = remaining_payment.amount_cents - payment_reversed_cents(payment_id);
    if (remaining <= 0) {
        pay_reversal_error_ = true;
        pay_reversal_message_ = "This payment is already fully reversed.";
        return;
    }

    try {
        reversals_repo_.reverse(current_user_->id, pos::db::reversal::kPayment, payment_id,
                                remaining, reason);
        pay_reversal_message_ = "Reversed " + std::to_string(remaining) + " cents of payment #" +
                                std::to_string(payment_id) + ".";
        pay_reason_[0] = '\0';
        payments_dirty_ = dash_dirty_ = true;
    } catch (const std::exception& ex) {
        pay_reversal_error_ = true;
        pay_reversal_message_ = ex.what();
    }
}

// Writes the header row and one example row for the current import kind, using
// the same column list App::preview_import() validates against.
void App::save_import_sample(const std::string& raw_path) {
    const std::string path = trim(raw_path.c_str());
    if (path.empty()) {
        import_error_ = true;
        import_message_ = "Set a CSV path first.";
        return;
    }

    std::string sample;
    if (import_kind_ == 0) {
        sample =
            "sku,name,cost_price_cents,selling_price_cents,tax_rate_bps,reorder_level,"
            "opening_stock,unit_type,brand,nominal_voltage,current_or_wattage,category,supplier\n"
            "SKT-13A,13A socket,1000,2000,1500,10,50,PCS,Schneider,230V,13A,Wiring,Apex Cables\n";
    } else if (import_kind_ == 1) {
        sample = "name,description\nTools,Hand tools and testers\n";
    } else {
        sample = "name,phone,contact_person,payment_terms_days,notes\n"
                 "Apex Cables,0700 000 111,Jane Doe,30,Main cable supplier\n";
    }

    // Never overwrite a file the user picked; a sample is disposable.
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        import_error_ = true;
        import_message_ = "Refusing to overwrite " + path + "; choose a new file name.";
        return;
    }
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        import_error_ = true;
        import_message_ = "Cannot write sample to " + path;
        return;
    }
    f << sample;
    if (!f) {
        import_error_ = true;
        import_message_ = "Write failed for " + path;
        return;
    }
    import_error_ = false;
    import_message_ = "Sample written to " + path;
}

// ---------------------------------------------------------------------------
// Money actions (Stage 9): payments, expenses, due reminders
// ---------------------------------------------------------------------------
void App::refresh_payments() {
    note_refresh();
    const std::string pay_from = pay_range_on_ ? trim(pay_from_) : trim(pay_date_);
    const std::string pay_to   = pay_range_on_ ? trim(pay_to_)   : trim(pay_date_);
    const std::string pay_method =
        (pay_method_filter_ > 0 && pay_method_filter_ <= 4) ? kPaymentMethods[pay_method_filter_ - 1]
                                                          : std::string();
    try {
        payment_rows_ = pay_range_on_ ? payments_repo_.list_range(pay_from, pay_to, pay_method, 500)
                                      : payments_repo_.list(pay_date_, 500);
        // Per-method totals and the inbound/outbound split for the day.
        for (int i = 0; i < 4; ++i) pay_method_totals_[i] = 0;
        pay_inbound_cents_ = pay_outbound_cents_ = 0;
        for (const auto& p : payment_rows_) {
            for (int i = 0; i < 4; ++i)
                if (p.method == pos::db::kPaymentMethods[i]) pay_method_totals_[i] += p.amount_cents;
            if (p.direction == "INBOUND_CUSTOMER") pay_inbound_cents_ += p.amount_cents;
            else pay_outbound_cents_ += p.amount_cents;
        }
        // Reversals created that day are netted by the summary cards below.
        pay_reversals_ = reversals_repo_.list_by_date(pay_date_);
        pay_reversal_total_ = 0;
        for (const auto& r : pay_reversals_)
            if (r.entity_type == pos::db::reversal::kPayment) pay_reversal_total_ += r.amount_cents;
        payments_dirty_ = false;
    } catch (const std::exception& ex) {
        payments_dirty_ = false;
        payments_error_ = true;
        payments_message_ = ex.what();
    }
}

void App::open_record_payment() {
    if (!current_user_) return;
    payments_error_ = false;
    payments_message_.clear();
    pay_form_visible_ = true;
    pay_direction_index_ = 0;   // cashiers may only collect inbound
    pay_method_index_ = 0;
    pay_supplier_index_ = 0;
    pay_reminder_index_ = 0;
    pay_amount_buf_[0] = '\0';
    pay_external_ref_[0] = '\0';
    try {
        pay_open_reminders_ = reminders_repo_.open(today_iso(), 200);
    } catch (const std::exception& ex) {
        payments_error_ = true;
        payments_message_ = ex.what();
    }
}

void App::record_payment() {
    if (!current_user_) return;
    pos::db::PaymentInput in;
    in.amount_cents = parse_i64(pay_amount_buf_);
    in.method       = kPaymentMethods[pay_method_index_];
    in.external_ref = trim(pay_external_ref_);

    if (pay_direction_index_ == 1) {
        in.direction      = "OUTBOUND_SUPPLIER";
        in.reference_type = "SUPPLIER_BILL";
        in.reference_id   = supplier_id_at(suppliers_, pay_supplier_index_);
        if (in.reference_id <= 0) {
            payments_error_ = true;
            payments_message_ = "Pick a supplier for an outbound payment.";
            return;
        }
    } else {
        in.direction = "INBOUND_CUSTOMER";
        const int reminder_index = pay_reminder_index_ - 1;
        if (reminder_index >= 0 &&
            reminder_index < static_cast<int>(pay_open_reminders_.size())) {
            in.reference_type = "DUE_REMINDER";
            in.reference_id   = pay_open_reminders_[reminder_index].id;
        } else {
            in.reference_type = "SALE";   // unlinked standalone collection
            in.reference_id   = 0;
        }
    }

    try {
        const std::int64_t id = payments_repo_.record(current_user_->id, in);
        const auto saved = payments_repo_.find_by_id(id);
        payments_message_ = "Recorded payment #" + std::to_string(id) + ".";
        payments_error_ = false;
        pay_form_visible_ = false;
        pay_amount_buf_[0] = '\0';
        pay_external_ref_[0] = '\0';
        payments_dirty_ = true;
        reminders_dirty_ = true;
        dash_dirty_ = true;
        if (saved) payment_rows_.insert(payment_rows_.begin(), *saved);
    } catch (const std::exception& ex) {
        // Refused by validation or authz (e.g. a cashier forcing an outbound
        // direction): keep the modal open with the reason and the typed values.
        payments_error_ = true;
        payments_message_ = ex.what();
        pay_form_visible_ = true;
    }
}

void App::refresh_expenses() {
    note_refresh();
    try {
        expense_rows_   = expenses_repo_.list(exp_from_, exp_to_, 500);
        expense_totals_ = expenses_repo_.totals_by_category(exp_from_, exp_to_);
        expense_grand_cents_ = expenses_repo_.total_cents(exp_from_, exp_to_);
        // 19b-2: the reversals of the listed expenses (shown on the page).
        expense_reversals_.clear();
        for (const auto& e : expense_rows_)
            for (const auto& r : expenses_repo_.reversals_for(e.id))
                expense_reversals_.push_back(r);
        expenses_dirty_ = false;
    } catch (const std::exception& ex) {
        expenses_dirty_ = false;
        expenses_error_ = true;
        expenses_message_ = ex.what();
    }
}

// 19b-2: reverse (never delete) the selected expense. The repository enforces
// the caps inside its transaction; the UI also refuses an empty reason.
void App::reverse_selected_expense() {
    if (!current_user_ || expense_reverse_selected_id_ <= 0) {
        expenses_error_ = true;
        expenses_message_ = "Select an expense to reverse.";
        return;
    }
    const std::string reason = trim(expense_reverse_reason_);
    if (reason.empty()) {
        expenses_error_ = true;
        expenses_message_ = "A reversal reason is required.";
        return;
    }
    const std::int64_t amount = parse_i64(expense_reverse_amount_);
    try {
        expenses_repo_.reverse_expense(expense_reverse_selected_id_, amount, reason,
                                       current_user_->id);
        expenses_error_ = false;
        expenses_message_ = "Expense reversed.";
        expense_reverse_reason_[0] = '\0';
        expense_reverse_amount_[0] = '\0';
        expenses_dirty_ = true;
        dash_dirty_ = true;
    } catch (const std::exception& ex) {
        expenses_error_ = true;
        expenses_message_ = ex.what();
    }
}

std::int64_t App::expense_reversed_cents(std::int64_t expense_id) {
    return expenses_repo_.reversed_cents(expense_id);
}

void App::open_record_expense() {
    if (!current_user_) return;
    expenses_error_ = false;
    expenses_message_.clear();
    expense_form_visible_ = true;
    exp_category_[0] = '\0';
    exp_title_[0] = '\0';
    exp_amount_buf_[0] = '\0';
    exp_payee_[0] = '\0';
    exp_notes_[0] = '\0';
    exp_method_index_ = 0;
    std::snprintf(exp_date_, sizeof exp_date_, "%s", today_iso().c_str());
}

void App::record_expense() {
    if (!current_user_) return;
    pos::db::ExpenseInput in;
    in.category     = trim(exp_category_);
    in.title        = trim(exp_title_);
    in.amount_cents = parse_i64(exp_amount_buf_);
    in.method       = kPaymentMethods[exp_method_index_];
    in.payee        = trim(exp_payee_);
    in.notes        = trim(exp_notes_);
    in.expense_date = trim(exp_date_);
    try {
        expenses_repo_.record(current_user_->id, in);
        expenses_message_ = "Recorded expense " + in.title + ".";
        expenses_error_ = false;
        expense_form_visible_ = false;
        expenses_dirty_ = true;
        dash_dirty_ = true;
    } catch (const std::exception& ex) {
        expenses_error_ = true;
        expenses_message_ = ex.what();
    }
}

void App::refresh_reminders() {
    note_refresh();
    try {
        reminder_rows_ = reminders_repo_.list(reminders_show_paid_, 500);
        if (reminder_selected_ >= static_cast<int>(reminder_rows_.size()))
            reminder_selected_ = -1;
        // Keep the payment modal's reminder picker in sync.
        pay_open_reminders_ = reminders_repo_.open(today_iso(), 200);
        reminders_dirty_ = false;
    } catch (const std::exception& ex) {
        reminders_dirty_ = false;
        reminders_error_ = true;
        reminders_message_ = ex.what();
    }
}

void App::open_create_reminder() {
    if (!current_user_) return;
    reminders_error_ = false;
    reminders_message_.clear();
    reminder_form_visible_ = true;
    reminder_editing_id_ = 0;
    reminder_party_index_ = 0;
    reminder_party_name_[0] = '\0';
    reminder_supplier_index_ = 0;
    reminder_reference_[0] = '\0';
    reminder_total_buf_[0] = '\0';
    reminder_notes_[0] = '\0';
    std::snprintf(reminder_due_date_, sizeof reminder_due_date_, "%s", today_iso().c_str());
}

void App::open_edit_reminder(std::int64_t reminder_id) {
    if (!current_user_) return;
    const auto r = reminders_repo_.find_by_id(reminder_id);
    if (!r) {
        reminders_error_ = true;
        reminders_message_ = "Reminder not found.";
        return;
    }
    reminders_error_ = false;
    reminders_message_.clear();
    reminder_form_visible_ = true;
    reminder_editing_id_ = r->id;
    reminder_party_index_ = (r->party_type == "SUPPLIER") ? 1 : 0;
    copy_buf(reminder_party_name_, sizeof reminder_party_name_, r->party_name);
    reminder_supplier_index_ = index_of_supplier(suppliers_, r->supplier_id);
    copy_buf(reminder_reference_, sizeof reminder_reference_, r->reference_code);
    copy_buf(reminder_total_buf_, sizeof reminder_total_buf_,
             std::to_string(r->total_amount_cents));
    copy_buf(reminder_due_date_, sizeof reminder_due_date_, r->due_date);
    copy_buf(reminder_notes_, sizeof reminder_notes_, r->notes);
}

void App::save_reminder() {
    if (!current_user_) return;
    pos::db::DueReminderInput in;
    in.party_type = reminder_party_index_ == 1 ? "SUPPLIER" : "CUSTOMER";
    in.party_name = trim(reminder_party_name_);
    in.supplier_id = in.party_type == "SUPPLIER"
                         ? supplier_id_at(suppliers_, reminder_supplier_index_) : 0;
    in.reference_code     = trim(reminder_reference_);
    in.total_amount_cents = parse_i64(reminder_total_buf_);
    in.due_date           = trim(reminder_due_date_);
    in.notes              = trim(reminder_notes_);
    try {
        if (reminder_editing_id_ == 0) {
            reminders_repo_.create(current_user_->id, in);
            reminders_message_ = "Created reminder for " + in.party_name + ".";
        } else {
            reminders_repo_.update(current_user_->id, reminder_editing_id_, in);
            reminders_message_ = "Updated reminder for " + in.party_name + ".";
        }
        reminders_error_ = false;
        reminder_form_visible_ = false;
        reminder_editing_id_ = 0;
        reminders_dirty_ = true;
        payments_dirty_ = true;
    } catch (const std::exception& ex) {
        reminders_error_ = true;
        reminders_message_ = ex.what();
        reminder_form_visible_ = true;
    }
}

void App::mark_reminders_overdue() {
    if (!current_user_) return;
    try {
        const int moved = reminders_repo_.mark_overdue(current_user_->id, today_iso());
        reminders_error_ = false;
        reminders_message_ = "Marked " + std::to_string(moved) + " reminder(s) overdue.";
        reminders_dirty_ = true;
    } catch (const std::exception& ex) {
        reminders_error_ = true;
        reminders_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Admin + account actions (Stage 10)
// ---------------------------------------------------------------------------
void App::refresh_users() {
    note_refresh();
    try {
        user_rows_ = users_.list(/*include_inactive=*/true);
        users_dirty_ = false;
    } catch (const std::exception& ex) {
        users_dirty_ = false;
        users_error_ = true;
        users_message_ = ex.what();
    }
}

void App::select_user(std::int64_t user_id) {
    selected_user_id_ = user_id;
    for (const auto& u : user_rows_) {
        if (u.id != user_id) continue;
        copy_buf(user_name_buf_, sizeof user_name_buf_, u.username);
        for (int i = 0; i < static_cast<int>(std::size(pos::db::kRoles)); ++i)
            if (u.role == pos::db::kRoles[i]) user_role_index_ = i;
        break;
    }
}

void App::create_user() {
    if (!current_user_) return;
    try {
        const std::string role = pos::db::kRoles[new_user_role_index_];
        const std::int64_t id = users_.create_user(current_user_->id, trim(new_user_name_),
                                                   new_user_pin_, role);
        users_message_ = "Created user " + trim(new_user_name_) + ".";
        users_error_ = false;
        new_user_name_[0] = '\0';
        new_user_pin_[0] = '\0';
        selected_user_id_ = id;
        users_dirty_ = true;
    } catch (const std::exception& ex) {
        users_error_ = true;
        users_message_ = ex.what();
    }
}

void App::save_user() {
    if (!current_user_ || selected_user_id_ == 0) return;
    try {
        const std::string role = pos::db::kRoles[user_role_index_];
        users_.update_user(current_user_->id, selected_user_id_, trim(user_name_buf_), role);
        users_message_ = "Updated user " + trim(user_name_buf_) + ".";
        users_error_ = false;
        users_dirty_ = true;
        // The signed-in account may be the one edited (rename/role change).
        if (current_user_->id == selected_user_id_) {
            if (const auto me = users_.find_by_id(current_user_->id)) current_user_ = *me;
        }
    } catch (const std::exception& ex) {
        users_error_ = true;
        users_message_ = ex.what();
    }
}

void App::set_user_active(std::int64_t user_id, bool active) {
    if (!current_user_) return;
    try {
        users_.set_active(current_user_->id, user_id, active);
        users_message_ = std::string("User ") + (active ? "activated." : "deactivated.");
        users_error_ = false;
        users_dirty_ = true;
    } catch (const std::exception& ex) {
        users_error_ = true;
        users_message_ = ex.what();
    }
}

void App::reset_user_pin() {
    if (!current_user_ || selected_user_id_ == 0) return;
    try {
        users_.reset_pin(current_user_->id, selected_user_id_, new_user_pin_);
        users_message_ = "PIN reset.";
        users_error_ = false;
        new_user_pin_[0] = '\0';
    } catch (const std::exception& ex) {
        users_error_ = true;
        users_message_ = ex.what();
    }
}

void App::refresh_settings() {
    note_refresh();
    try {
        settings_rows_ = settings_repo_.all();
        settings_buf_count_ = 0;
        settings_bufs_.reset();
        settings_bufs_ = std::make_unique<char[][256]>(settings_rows_.size());
        for (std::size_t i = 0; i < settings_rows_.size(); ++i)
            copy_buf(settings_bufs_[i], sizeof settings_bufs_[i], settings_rows_[i].value);
        settings_buf_count_ = settings_rows_.size();
        settings_error_ = false;
        settings_dirty_ = false;
    } catch (const std::exception& ex) {
        settings_dirty_ = false;
        settings_error_ = true;
        settings_message_ = ex.what();
    }
}

void App::save_setting(std::size_t index) {
    if (!current_user_ || !settings_bufs_ || index >= settings_buf_count_) return;
    const std::string& key = settings_rows_[index].key;
    const std::string value = trim(settings_bufs_[index]);
    try {
        // Numeric settings go through set_int so their ranges are enforced.
        if (key == "default_tax_bps" || key == "low_stock_threshold") {
            settings_repo_.set_int(current_user_->id, key, parse_i64(settings_bufs_[index]));
        } else if (key == "business_timezone") {
            // Stage 20: reject a malformed zone at save time; never fall back to a
            // silently-wrong day boundary.
            if (!pos::core::is_valid_business_zone(value))
                throw std::invalid_argument(
                    "Unknown timezone '" + value +
                    "'. Use an IANA name such as Africa/Nairobi, or leave empty for "
                    "machine local.");
            settings_repo_.set(current_user_->id, key, value);
        } else {
            settings_repo_.set(current_user_->id, key, value);
        }
        settings_message_ = "Saved " + key + ".";
        settings_error_ = false;
        settings_dirty_ = true;
        dash_dirty_ = true;
    } catch (const std::exception& ex) {
        settings_error_ = true;
        settings_message_ = ex.what();
    }
}

void App::refresh_activity_log() {
    note_refresh();
    try {
        pos::db::AuditFilter filter;
        filter.from_date   = trim(audit_from_);
        filter.to_date     = trim(audit_to_);
        if (audit_user_index_ > 0 &&
            audit_user_index_ <= static_cast<int>(audit_users_.size()))
            filter.username = audit_users_[audit_user_index_ - 1];
        if (audit_action_index_ > 0 &&
            audit_action_index_ <= static_cast<int>(audit_actions_.size()))
            filter.action_type = audit_actions_[audit_action_index_ - 1];

        if (audit_users_.empty()) audit_users_ = audit_repo_.distinct_usernames();
        if (audit_actions_.empty()) audit_actions_ = audit_repo_.distinct_action_types();
        audit_rows_ = audit_repo_.list(filter, 500);
        audit_error_ = false;
        audit_dirty_ = false;
    } catch (const std::exception& ex) {
        audit_dirty_ = false;
        audit_error_ = true;
        audit_message_ = ex.what();
    }
}

// Stage 18b: a shelf label for one product. Uses the same print path as a
// receipt, so an unset printer falls back to receipt_path.
void App::print_product_label(std::int64_t product_id) {
    const auto p = products_.find_electrical(product_id);
    if (!p) {
        inventory_error_ = true;
        inventory_message_ = "Product not found.";
        return;
    }
    pos::settings::ShopSettings shop(settings_repo_);
    pos::hardware::LabelData label;
    label.name        = p->base.name;
    label.price_cents = p->base.selling_price_cents;
    label.barcode     = p->base.barcode;
    const std::string bytes = pos::hardware::format_label_escpos(label, shop.currency_label());
    print_to_configured_printer(bytes, "label-" + safe_file_stem(p->base.sku));
    inventory_error_ = print_error_;
    inventory_message_ = print_message_;
}

// Stage 18c: the Settings "Test printer" action. The same print_with_fallback()
// path as a real receipt, so it reports exactly what a receipt would: a printer
// sends the page, an unset printer says "no printer configured …", an unknown
// queue says "cannot open printer … (Win32 1801)", and either failure falls back
// to receipt_path.
void App::run_printer_test() {
    pos::settings::ShopSettings shop(settings_repo_);
    const std::string page =
        pos::hardware::format_printer_test_page(shop.shop_name(), today_iso(), shop.currency_label());
    print_to_configured_printer(page, "printer-test");
    printer_test_message_ = print_message_;
    printer_test_error_   = print_error_;
}

// Fills the settings-derived receipt fields from ShopSettings. The single place
// both receipt builders (checkout and reprint) get their shop identity.
void App::apply_shop_settings(pos::hardware::Receipt& r) {
    pos::settings::ShopSettings shop(settings_repo_);
    r.shop_name      = shop.shop_name();
    r.header_lines   = shop.receipt_header_lines();
    r.footer_lines   = shop.receipt_footer_lines();
    r.currency_label = shop.currency_label();
    // Stage 26.5a: print shop identity + VAT fields on the receipt header when
    // set ("" = not printed). Display-only; never changes how money is stored.
    const std::string addr  = shop.shop_address();
    const std::string phone = shop.shop_phone();
    const std::string vat   = shop.vat_number();
    const std::string pin   = shop.business_pin();
    if (!addr.empty())  r.header_lines.push_back(addr);
    if (!phone.empty()) r.header_lines.push_back("Tel: " + phone);
    if (!vat.empty())   r.header_lines.push_back("VAT No. " + vat);
    if (!pin.empty())   r.header_lines.push_back("PIN " + pin);
}

void App::refresh_about() {
    note_refresh();
    try {
        const int schema_version = pos::db::Migrator::target_version();
        pos::settings::ShopSettings shop(settings_repo_);
        about_info_ = std::string("POSApp — ") + shop.shop_name() + "\n" +
                      "Schema version: " + std::to_string(schema_version) + "\n" +
                      "Database: " + db_.path();
        // PRAGMA integrity_check returns one row: "ok" or the first problem.
        const std::string integrity = db_.scalar_text("PRAGMA integrity_check;");
        about_integrity_ = integrity.empty() ? "check returned no rows" : integrity;
        about_error_ = false;
        about_dirty_ = false;
    } catch (const std::exception& ex) {
        about_dirty_ = false;
        about_error_ = true;
        about_info_ = ex.what();
    }
}

void App::change_own_pin() {
    if (!current_user_) return;
    account_error_ = true;
    if (account_new_pin_[0] == '\0') {
        account_message_ = "Enter a new PIN.";
        return;
    }
    if (std::string(account_new_pin_) != account_confirm_pin_) {
        account_message_ = "The new PIN and its confirmation do not match.";
        return;
    }
    // Re-authenticate the current PIN so an unattended terminal cannot be
    // re-keyed by someone who walks up to it.
    if (!users_.authenticate(current_user_->username, account_current_pin_)) {
        account_message_ = "Current PIN is incorrect.";
        return;
    }
    try {
        users_.change_pin(current_user_->id, account_new_pin_);
        // write_pin() cleared must_change_pin in the database; mirror it in the
        // session so the rail re-enables immediately and a re-login is not
        // required. If the change did not clear, keep the user locked down.
        const auto fresh = users_.find_by_id(current_user_->id);
        current_user_->must_change_pin = !fresh || fresh->must_change_pin;
        account_message_ = current_user_->must_change_pin
                               ? "PIN changed, but the must-change flag is still set."
                               : "PIN changed.";
        account_error_ = current_user_->must_change_pin;
        account_current_pin_[0] = '\0';
        account_new_pin_[0] = '\0';
        account_confirm_pin_[0] = '\0';
    } catch (const std::exception& ex) {
        account_message_ = ex.what();
    }
}

// ---------------------------------------------------------------------------
// Bulk import (Stage 11)
// ---------------------------------------------------------------------------
namespace {

// Lower-case, trimmed copy for header matching.
std::string normalise_header(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    s = s.substr(first);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

// Column name -> index, -1 when absent.
std::vector<int> header_index(const std::vector<std::string>& header,
                              const std::vector<std::string>& wanted) {
    std::vector<int> out(wanted.size(), -1);
    for (std::size_t h = 0; h < header.size(); ++h) {
        const std::string key = normalise_header(header[h]);
        for (std::size_t w = 0; w < wanted.size(); ++w)
            if (key == wanted[w]) out[w] = static_cast<int>(h);
    }
    return out;
}

// Trimmed copy (App::trim is private; these helpers are free functions).
std::string trimmed(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

// Strict integer parse used by the importer: rejects empty, garbage and
// out-of-range text instead of silently becoming 0 like App::parse_i64().
bool strict_i64(const std::string& raw, std::int64_t& out) {
    const std::string t = trimmed(raw);
    if (t.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const long long v = std::strtoll(t.c_str(), &end, 10);
    if (errno == ERANGE || end == t.c_str() || *end != '\0') return false;
    out = static_cast<std::int64_t>(v);
    return true;
}

std::string cell(const std::vector<std::string>& row, int index) {
    if (index < 0 || index >= static_cast<int>(row.size())) return {};
    return trimmed(row[static_cast<std::size_t>(index)]);
}

std::int64_t find_category_by_name(const std::vector<pos::db::Category>& list,
                                   const std::string& name) {
    for (const auto& c : list) if (c.name == name) return c.id;
    return 0;
}

std::int64_t find_supplier_by_name(const std::vector<pos::db::Supplier>& list,
                                   const std::string& name) {
    for (const auto& s : list) if (s.name == name) return s.id;
    return 0;
}

} // namespace

void App::print_last_receipt() {
    if (receipt_escpos_.empty()) {
        print_error_ = true;
        print_message_ = "No receipt to print.";
        return;
    }
    print_to_configured_printer(receipt_escpos_, receipt_file_stem_);
}

// Sends ESC/POS bytes to the configured printer and, when the printer is unset
// or refuses, writes them to receipt_path so a record always exists. The sale is
// already committed, so a failed print is reported, never rolled back.
void App::print_to_configured_printer(const std::string& bytes,
                                      const std::string& file_stem) {
    ++print_attempts_;   // 19b-1: lets the hotkey test assert "prints exactly once"
    pos::settings::ShopSettings shop(settings_repo_);
    // Stage 20 Phase 3a: printer -> PDF -> raw .escpos -> "no output configured".
    // The PDF is the receipt's own; other outputs (label, test page) pass an empty
    // PDF so they fall through to the raw file as before.
    const auto out = pos::hardware::deliver_receipt(
        shop.printer_path(), shop.receipt_pdf_path(), shop.receipt_path(), file_stem, bytes,
        receipt_pdf_);
    print_error_ = !out.printed && out.pdf_file.empty() && out.raw_file.empty();
    print_message_ = out.message;
}

void App::refresh_reports() {
    note_refresh();
    // 19c-1: the range is the single day when the toggle is off, and the range
    // functions are the day functions with from == to, so the two paths agree.
    const std::string from = rep_range_on_ ? trim(rep_from_) : trim(rep_date_);
    const std::string to   = rep_range_on_ ? trim(rep_to_)   : trim(rep_date_);
    try {
        rep_summary_   = reports_.daily_summary_range(from, to);
        rep_receipts_  = reports_.day_receipts_range(from, to);
        rep_tenders_   = reports_.tender_breakdown_range(from, to);
        rep_profit_    = reports_.profit_summary_range(from, to);
        rep_valuation_ = reports_.stock_valuation();
        rep_expenses_cents_ = expenses_repo_.total_cents(from, to);
        rep_net_after_expenses_ = rep_profit_.gross_profit_cents - rep_expenses_cents_;
        rep_cashiers_  = reports_.per_cashier_range(from, to);
        reports_error_ = false;
        reports_dirty_ = false;
    } catch (const std::exception& ex) {
        reports_dirty_ = false;
        reports_error_ = true;
        reports_message_ = ex.what();
    }
}

void App::export_reports_csv() {
    std::string path = trim(rep_csv_path_);
    if (path.empty()) {
        reports_error_ = true;
        reports_message_ = "Set a CSV path first.";
        return;
    }
    // Default to the configured export directory when a bare file name is given.
    if (path.find('/') == std::string::npos && path.find('\\') == std::string::npos) {
        const std::string dir = pos::settings::ShopSettings(settings_repo_).csv_export_path();
        if (!dir.empty()) path = dir + "/" + path;
    }
    std::string error;
    try {
        if (!reports_.export_daily_csv(rep_date_, path, &error)) {
            reports_error_ = true;
            reports_message_ = "Export failed: " + error;
            return;
        }
        reports_error_ = false;
        reports_message_ = "Exported report to " + path;
    } catch (const std::exception& ex) {
        reports_error_ = true;
        reports_message_ = std::string("Export failed: ") + ex.what();
    }
}

void App::preview_import() {
    if (!current_user_) return;
    import_error_ = false;
    import_message_.clear();
    import_header_.clear();
    import_cells_.clear();
    import_errors_.clear();

    const std::string path = trim(import_path_);   // member context: member trim
    // The parse runs on the UI thread and holds the write lock at commit, so a
    // runaway file must be refused up front instead of freezing the register.
    constexpr std::uintmax_t kMaxImportBytes = 8u * 1024u * 1024u;
    std::string text;
    {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec) {
            import_error_ = true;
            import_message_ = "Cannot read file: " + path;
            return;
        }
        if (size > kMaxImportBytes) {
            import_error_ = true;
            import_message_ = "File is larger than 8 MB; split it into smaller imports.";
            return;
        }
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            import_error_ = true;
            import_message_ = "Cannot open file: " + path;
            return;
        }
        std::stringstream ss;
        ss << f.rdbuf();
        text = ss.str();
    }

    const pos::core::CsvDocument doc = pos::core::parse_csv(text);
    import_header_ = doc.header;
    if (!doc.error.empty()) {
        import_error_ = true;
        import_message_ = "CSV error: " + doc.error;
        return;
    }

    // Which columns this kind needs; extras are ignored.
    std::vector<std::string> wanted;
    if (import_kind_ == 0) {
        wanted = {"sku", "name", "cost_price_cents", "selling_price_cents",
                  "tax_rate_bps", "reorder_level", "opening_stock", "unit_type",
                  "brand", "nominal_voltage", "current_or_wattage", "category", "supplier"};
    } else if (import_kind_ == 1) {
        wanted = {"name", "description"};
    } else {
        wanted = {"name", "phone", "contact_person", "payment_terms_days", "notes"};
    }
    const std::vector<int> idx = header_index(doc.header, wanted);
    const std::size_t required = import_kind_ == 0 ? 4 : 1;
    for (std::size_t w = 0; w < required; ++w) {
        if (idx[w] < 0) {
            import_error_ = true;
            import_message_ = "Missing required column '" + wanted[w] + "'.";
            return;
        }
    }

    if (categories_.empty() || suppliers_.empty()) {
        try { refresh_catalog_lookups(); } catch (const std::exception&) {}
    }

    for (const auto& rec : doc.rows) {
        const auto& row = rec.fields;
        std::string err;

        if (import_kind_ == 0) {
            const std::string sku  = cell(row, idx[0]);
            const std::string name = cell(row, idx[1]);
            std::int64_t cost = 0, price = 0, tax = 0, reorder = 0, opening = 0;
            if (sku.empty())  err = "sku is required";
            else if (name.empty()) err = "name is required";
            else if (!strict_i64(cell(row, idx[2]), cost)) err = "cost_price_cents is not an integer";
            else if (!strict_i64(cell(row, idx[3]), price)) err = "selling_price_cents is not an integer";
            else if (!cell(row, idx[4]).empty() && !strict_i64(cell(row, idx[4]), tax))
                err = "tax_rate_bps is not an integer";
            else if (!cell(row, idx[5]).empty() && !strict_i64(cell(row, idx[5]), reorder))
                err = "reorder_level is not an integer";
            else if (!cell(row, idx[6]).empty() && !strict_i64(cell(row, idx[6]), opening))
                err = "opening_stock is not an integer";
            else if (cost < 0 || price < 0) err = "prices must be >= 0";
            else if (tax < 0 || tax > 10000) err = "tax_rate_bps must be within 0..10000";
            else if (reorder < 0 || opening < 0) err = "quantities must be >= 0";
            // A duplicate SKU is rejected by the repository at commit time; the
            // import commits as one transaction, so any duplicate aborts it all.
            else if (products_.find_by_sku(sku)) err = "sku already exists";
            if (err.empty()) {
                const std::string unit = cell(row, idx[7]);
                if (!unit.empty() && !pos::core::is_valid_unit_type(unit))
                    err = "unknown unit_type '" + unit + "'";
            }
            if (err.empty()) {
                const std::string category = cell(row, idx[11]);
                const std::string supplier = cell(row, idx[12]);
                if (!category.empty() && find_category_by_name(categories_, category) == 0)
                    err = "unknown category '" + category + "'";
                else if (!supplier.empty() && find_supplier_by_name(suppliers_, supplier) == 0)
                    err = "unknown supplier '" + supplier + "'";
            }
        } else if (import_kind_ == 1) {
            if (cell(row, idx[0]).empty()) err = "name is required";
            else if (find_category_by_name(categories_, cell(row, idx[0])) != 0)
                err = "category already exists";
        } else {
            const std::string name = cell(row, idx[0]);
            std::int64_t terms = 0;
            if (name.empty()) err = "name is required";
            else if (!cell(row, idx[3]).empty() && !strict_i64(cell(row, idx[3]), terms))
                err = "payment_terms_days is not an integer";
            else if (terms < 0) err = "payment_terms_days must be >= 0";
            else if (find_supplier_by_name(suppliers_, name) != 0)
                err = "supplier already exists";
        }

        import_cells_.push_back(row);
        import_errors_.push_back(err);
    }

    import_message_ = "Preview ready.";
}

void App::commit_import() {
    if (!current_user_ || import_cells_.empty()) return;

    for (const auto& e : import_errors_) {
        if (!e.empty()) {
            import_error_ = true;
            import_message_ = "Fix the row errors before committing.";
            return;
        }
    }

    std::vector<std::string> wanted;
    if (import_kind_ == 0) {
        wanted = {"sku", "name", "cost_price_cents", "selling_price_cents",
                  "tax_rate_bps", "reorder_level", "opening_stock", "unit_type",
                  "brand", "nominal_voltage", "current_or_wattage", "category", "supplier"};
    } else if (import_kind_ == 1) {
        wanted = {"name", "description"};
    } else {
        wanted = {"name", "phone", "contact_person", "payment_terms_days", "notes"};
    }
    const std::vector<int> idx = header_index(import_header_, wanted);

    // One transaction for the entire file. Each repository call nests as a
    // SAVEPOINT inside this outer transaction (see Transaction), so a failure
    // on any row rolls back every row imported before it.
    try {
        pos::db::FileTransaction tx(db_);
        std::size_t done = 0;
        for (const auto& row : import_cells_) {
            if (import_kind_ == 0) {
                pos::core::ElectricalProductInput in;
                in.sku                 = cell(row, idx[0]);
                in.name                = cell(row, idx[1]);
                strict_i64(cell(row, idx[2]), in.cost_price_cents);
                strict_i64(cell(row, idx[3]), in.selling_price_cents);
                strict_i64(cell(row, idx[4]), in.tax_rate_bps);
                strict_i64(cell(row, idx[5]), in.reorder_level);
                std::int64_t opening = 0;
                strict_i64(cell(row, idx[6]), opening);
                const std::string unit = cell(row, idx[7]);
                if (!unit.empty()) in.unit_type = unit;
                in.brand               = cell(row, idx[8]);
                in.nominal_voltage     = cell(row, idx[9]);
                in.current_or_wattage  = cell(row, idx[10]);
                in.category_id = find_category_by_name(categories_, cell(row, idx[11]));
                in.supplier_id = find_supplier_by_name(suppliers_, cell(row, idx[12]));
                products_.create_electrical(current_user_->id, in, opening);
            } else if (import_kind_ == 1) {
                categories_repo_.create(current_user_->id, cell(row, idx[0]),
                                        cell(row, idx[1]));
            } else {
                pos::db::SupplierInput in;
                in.name = cell(row, idx[0]);
                in.phone = cell(row, idx[1]);
                in.contact_person = cell(row, idx[2]);
                strict_i64(cell(row, idx[3]), in.payment_terms_days);
                in.notes = cell(row, idx[4]);
                suppliers_repo_.create(current_user_->id, in);
            }
            ++done;
        }
        tx.commit();
        import_message_ = "Imported " + std::to_string(done) + " row(s).";
        import_error_ = false;
        import_cells_.clear();
        import_errors_.clear();
        invalidate_catalog();
    } catch (const std::exception& ex) {
        import_error_ = true;
        import_message_ = std::string("Import rolled back: ") + ex.what();
    }
}

// ---------------------------------------------------------------------------
// Refresh timing (synchronous DB)
// ---------------------------------------------------------------------------
void App::note_refresh() {
    refreshing_ = true;
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%H:%M:%SZ", &tm);
    // Stage 21 (1x-theme-6): the stamp is UTC; as_of() labels it "UTC <time>"
    // and the business-day local time comes from the single Stage 20 boundary.
    refreshed_stamp_ = buf;
}

bool App::is_refreshing() const { return refreshing_; }

void App::refresh_done() { refreshing_ = false; }

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
// Stage 20: the ONE day boundary. Every page default and every "today" goes
// through here, so the business day is the configured timezone's local day (the
// machine's by default), not UTC. See pos::core::BusinessDay.
std::string App::today_iso() {
    pos::settings::ShopSettings shop(settings_repo_);
    return pos::core::today_business_date(shop.business_timezone());
}

std::string App::business_date_offset(int days) {
    pos::settings::ShopSettings shop(settings_repo_);
    return pos::core::business_date_offset(shop.business_timezone(), days);
}

std::string App::now_iso() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string App::trim(const std::string& s) {
    const std::size_t begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return std::string();
    const std::size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(begin, end - begin + 1);
}

std::int64_t App::parse_i64(const char* s) {
    if (!s || !*s) return 0;
    return static_cast<std::int64_t>(std::strtoll(s, nullptr, 10));
}

} // namespace pos::ui
