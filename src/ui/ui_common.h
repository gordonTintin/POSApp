#pragma once

// Stage 6 UI toolkit: shared design tokens + state components for the
// per-page renderers in src/ui/pages/.
//
// The tokens are the Dear ImGui adaptation of
//   design-system/electrical-pos/MASTER.md
// (high-contrast dark, dense dashboard, subtle motion, Swiss/minimal
// hierarchy). Everything a page needs to present a consistent empty /
// loading / error / permission-denied state is in this header so the
// individual page files can stay focused on layout.
//
// Monetary/quantity maths, authorization and all Transaction / audit_logs /
// sync_queue writes live in the repositories and App actions — never here.

#include <clocale>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include "core/Currency.h"

namespace pos::ui::ui {

// ---------------------------------------------------------------------------
// Design tokens (MASTER.md palette + spacing + rounding).
// Values are 0..1 float colors and pixel metrics; the hex source is in the
// comment next to each so a future re-skin is a one-line change.
// ---------------------------------------------------------------------------
namespace tok {

// Stage 21 (1x-theme): LIGHT SaaS analytics palette. This deliberately
// overrides the dark MASTER.md palette (design-system/electrical-pos/MASTER.md)
// per the 1x-theme scope — the reference is a light CapturePOS/HALO LAB-style
// dashboard: canvas #F7F8FA, white cards, #E3E2E9 dividers, #1A55FF primary.

// Surfaces.
constexpr ImVec4 bg        {0.9686f, 0.9725f, 0.9804f, 1.0f};  // #F7F8FA canvas
constexpr ImVec4 card      {1.0000f, 1.0000f, 1.0000f, 1.0f};  // #FFFFFF surface
constexpr ImVec4 child_bg  {1.0000f, 1.0000f, 1.0000f, 1.0f};  // #FFFFFF child surface
constexpr ImVec4 title_bg  {0.9843f, 0.9882f, 0.9922f, 1.0f};  // #FBFCFD header/rail
constexpr ImVec4 muted     {0.9490f, 0.9529f, 0.9647f, 1.0f};  // #F2F3F6 input/field fill
constexpr ImVec4 border    {0.8902f, 0.8863f, 0.9137f, 1.0f};  // #E3E2E9 divider/border
constexpr ImVec4 divisor   {0.9294f, 0.9294f, 0.9451f, 1.0f};  // #EDEDF1 subtle row divider

// Brand / accent: primary blue.
constexpr ImVec4 primary   {0.1020f, 0.3333f, 1.0000f, 1.0f};  // #1A55FF
constexpr ImVec4 secondary {0.9294f, 0.9490f, 1.0000f, 1.0f};  // #EDF2FF tinted active
constexpr ImVec4 accent    {0.1020f, 0.3333f, 1.0000f, 1.0f};  // #1A55FF primary
constexpr ImVec4 accent_hi {0.0902f, 0.2824f, 0.8588f, 1.0f};  // #1748DB hover
constexpr ImVec4 accent_lo {0.0706f, 0.2392f, 0.7216f, 1.0f};  // #123DB8 active
constexpr ImVec4 on_accent {1.0000f, 1.0000f, 1.0000f, 1.0f};  // #FFFFFF

// Text (industry standard light UI).
constexpr ImVec4 text      {0.0588f, 0.0902f, 0.1647f, 1.0f};  // #0F172A primary
constexpr ImVec4 text_dim  {0.2784f, 0.3333f, 0.4078f, 1.0f};  // #475569 secondary
constexpr ImVec4 text_faint{0.5804f, 0.6392f, 0.7216f, 1.0f};  // #94A3B8 muted

// Semantic state colors (dots, delta badges, banners on light surfaces).
constexpr ImVec4 success   {0.0863f, 0.6392f, 0.2902f, 1.0f};  // #16A34A ok
constexpr ImVec4 warning   {0.8510f, 0.4667f, 0.0235f, 1.0f};  // #D97706 warn
constexpr ImVec4 error     {0.8627f, 0.1490f, 0.1490f, 1.0f};  // #DC2626 danger
constexpr ImVec4 info      {0.1020f, 0.3333f, 1.0000f, 1.0f};  // #1A55FF accent-as-info
constexpr ImVec4 neutral   {0.3882f, 0.4549f, 0.5451f, 1.0f};  // #64748B neutral

// Vista-style control chrome (Stage 23-2): default button fill, border, hover,
// pressed (accent-tinted) — applied once in apply_theme(). Primary actions use
// PrimaryButton() (solid blue fill + white text).
constexpr ImVec4 btn_fill        {1.0000f, 1.0000f, 1.0000f, 1.0f};  // #FFFFFF
constexpr ImVec4 btn_border      {0.7804f, 0.7961f, 0.8314f, 1.0f};  // #C7CBD4
constexpr ImVec4 btn_hover       {0.9333f, 0.9490f, 1.0000f, 1.0f};  // #EEF2FF
constexpr ImVec4 btn_active      {0.8784f, 0.9098f, 1.0000f, 1.0f};  // #E0E8FF accent tint
constexpr ImVec4 btn_disabled_bg {0.9490f, 0.9529f, 0.9647f, 1.0f};  // #F2F3F6
constexpr float  btn_radius      = 6.0f;

// Soft state fills for badges (tinted background behind status text).
constexpr ImVec4 ok_bg     {0.8588f, 0.9608f, 0.8863f, 1.0f};  // #DBF5E2
constexpr ImVec4 warn_bg   {0.9922f, 0.9373f, 0.8392f, 1.0f};  // #FDEFD6 warm tint
constexpr ImVec4 danger_bg {0.9961f, 0.8863f, 0.8863f, 1.0f};  // #FEE2E2
constexpr ImVec4 neutral_bg{0.9294f, 0.9373f, 0.9647f, 1.0f};  // #EDEFF6
constexpr ImVec4 accent_bg {0.9294f, 0.9490f, 1.0000f, 1.0f};  // #EDF2FF

// Frame hover/active steps above `muted`.
constexpr ImVec4 frame_hover  {0.9294f, 0.9373f, 0.9608f, 1.0f};  // #EDEFF5
constexpr ImVec4 frame_active {0.8902f, 0.9059f, 0.9451f, 1.0f};  // #E3E7F1

// Spacing scale (dense/dashboard: 2/4/8/12/16/24/32).
constexpr float space_xs   = 2.0f;
constexpr float space_sm   = 4.0f;
constexpr float space_md   = 8.0f;
constexpr float space_lg   = 12.0f;
constexpr float space_xl   = 16.0f;
constexpr float space_xxl  = 24.0f;
constexpr float space_xxxl = 32.0f;

// Rounding (buttons 8, cards 12).
constexpr float round_xs = 4.0f;
constexpr float round_sm = 6.0f;
constexpr float round_md = 8.0f;
constexpr float round_lg = 12.0f;
constexpr float round_xl = 16.0f;

// Layout sizing tokens (Stage 21).
constexpr float rail_width         = 72.0f;   // slim icon rail (pre-22-2; kept for reference)
constexpr float rail_width_wide    = 210.0f;  // Stage 22-2: labeled frosted-pill rail
constexpr float rail_pill_h        = 40.0f;   // pill row height
constexpr float rail_pill_radius   = 14.0f;   // iOS-style pill corner radius
constexpr float rail_icon_w        = 24.0f;   // glyph box inside the pill
constexpr float header_height      = 56.0f;   // top header bar
constexpr float card_padding       = 16.0f;   // inner padding of a card
constexpr float card_radius        = 12.0f;   // rounded card rect
constexpr float table_row_height   = 32.0f;   // compact data-grid row
constexpr float gutter             = 16.0f;   // space between cards/columns
constexpr float compact_bar_height = 8.0f;    // horizontal comparison bar
constexpr float delta_badge_h      = 20.0f;   // delta pill height

// Stage 21 (1x-theme-6): standard data-grid scroll heights (pixels). Replaces
// the scattered per-page literals (240/280/300/340/360/420) so every page's
// table scrolls the same way. Compact = secondary detail tables, regular =
// primary lists, tall = the longest lists (controller log, import preview).
constexpr float scroll_rows_sm   = 240.0f;
constexpr float scroll_rows_md   = 300.0f;
constexpr float scroll_rows_lg   = 340.0f;
constexpr float scroll_rows_xl   = 420.0f;
constexpr float pane_picker_h    = 108.0f;   // ambiguous-search match picker
constexpr float pane_receipt_h   = 220.0f;   // receipt preview child
constexpr float pane_receipt_lg  = 240.0f;   // tall receipt preview child
constexpr float login_card_h     = 430.0f;   // login card centering estimate

} // namespace tok

// Fixed rail width in pixels: slim icon rail (kept as an alias of the token so
// existing call sites keep compiling).
constexpr float rail_width = tok::rail_width;

// ---------------------------------------------------------------------------
// Style + fonts (implemented in App.cpp so the directory scan for
// assets/fonts/ lives in a single translation unit).
// ---------------------------------------------------------------------------
// Applies the MASTER.md tokens to the global ImGuiStyle and loads the
// typefaces: Rubik for display text (headings / metric values) and Nunito
// Sans for body, falling back to ImGui's default font when the .ttf files are
// not present. Safe to call once, right after ImGui::CreateContext().
void apply_theme();

// The display font (Rubik when present, otherwise the best available face or
// ImGui's default). Always non-null once apply_theme() has run; pages read it
// through the big_text / section_heading helpers rather than touching ImGui.
ImFont* heading_font();
ImFont* body_font();
ImFont* mono_font();

// True when a custom .ttf face was actually loaded (vs the default font), so
// the helpers can size display text appropriately.
bool custom_fonts_loaded();

// Stage 21 theme-3: startup self-check (cached ImFont* non-null and members of
// the current ImGuiContext's atlas) and context-teardown clear. shutdown_theme()
// MUST run before every ImGui::DestroyContext().
bool verify_fonts();
void shutdown_theme();

// RAII PushFont/PopFont wrappers for call-site font selection. A null face is
// a no-op so the default font path never dereferences null.
struct ScopedFont {
    bool pushed = false;
    explicit ScopedFont(ImFont* f) {
        if (f) { ImGui::PushFont(f); pushed = true; }
    }
    ~ScopedFont() { if (pushed) ImGui::PopFont(); }
    ScopedFont(const ScopedFont&) = delete;
    ScopedFont& operator=(const ScopedFont&) = delete;
};

// ---------------------------------------------------------------------------
// Formatting + small layout helpers.
// ---------------------------------------------------------------------------

// Formats cents into a caller-provided stack buffer (allocation-free; the page
// renders these cells every frame). Kept for the existing call sites.
inline const char* money_buf(char (&buf)[32], std::int64_t cents) {
    pos::core::format_money_into(buf, sizeof buf, cents);
    return buf;
}

// Stage 26.1: the tax line label. 0 bps shows "Zero-rated" (the catalog's
// zero-rated products carry 0; "Exempt" is the same 0-bps value with no
// distinguishable data); positive rates show the VAT rate as a percent, with
// the decimal dropped when it is whole (1600 -> "VAT 16%", 1250 -> "VAT 12.5%").
inline std::string tax_label(std::int64_t bps) {
    if (bps <= 0) return "Zero-rated";
    if (bps % 100 == 0) return "VAT " + std::to_string(bps / 100) + "%";
    return "VAT " + std::to_string(bps / 1000) + "." +
           std::to_string(bps % 1000 / 100) + "%";
}

// Trim leading/trailing ASCII whitespace (display-side filter helpers only).
inline std::string trim_copy(const char* s) {
    if (!s) return {};
    std::string out;
    bool started = false;
    for (const char* p = s; *p; ++p) {
        const bool ws = (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n');
        if (ws) {
            if (started) out.push_back(*p);
        } else {
            started = true;
            out.push_back(*p);
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t' ||
                            out.back() == '\r' || out.back() == '\n'))
        out.pop_back();
    return out;
}

// Stage 26.2: KSh major-unit input -> stored integer minor units, at the UI
// boundary only (the stored unit is int64_t minor units, unchanged).
// Parse rules (tested in the report): optional whitespace, then digits with at
// most ONE decimal point and AT MOST two decimals; empty parses as 0; anything
// else (non-digit, negative, two decimal points, 3+ decimals) is nullopt —
// 5.555 is rejected, never truncated. Rounding happens only here; every number
// downstream of this function is integer minor units.
inline std::optional<std::int64_t> major_to_cents(const char* s) {
    const std::string t = trim_copy(s);
    if (t.empty()) return std::int64_t{0};
    const auto kMax = std::numeric_limits<std::int64_t>::max();
    std::int64_t units = 0;
    int frac = 0;    // the parsed decimal digits as a base-10 number, 0..99
    int n_frac = 0;  // how many decimal digits were parsed, 0..2
    bool seen_frac = false;
    for (const char c : t) {
        if (c == '.') {
            if (seen_frac) return std::nullopt;  // one decimal point at most
            seen_frac = true;
            continue;
        }
        if (c < '0' || c > '9') return std::nullopt;  // rejects '-', letters, ...
        const std::int64_t d = static_cast<std::int64_t>(c - '0');
        if (seen_frac) {
            if (n_frac >= 2) return std::nullopt;  // no silent truncation
            frac = frac * 10 + static_cast<int>(d);
            ++n_frac;
        } else {
            // Guard so units*100 can never overflow: units is capped at kMax/100.
            if (units > (kMax / 100 - d) / 10) return std::nullopt;
            units = units * 10 + d;
        }
    }
    // One parsed decimal digit is tenths ("5.5" -> 50 hundredths); two are
    // hundredths ("5.05" -> 5). n_frac keeps the leading zero honest.
    const std::int64_t hundredths =
        (n_frac == 1) ? static_cast<std::int64_t>(frac) * 10
                      : static_cast<std::int64_t>(frac);
    return units * 100 + hundredths;
}

// Stage 26.2: the display half of the same boundary. Minor units -> KSh major
// string with two decimals trimmed to the needed precision (1234 -> "12.34",
// 1230 -> "12.3", 1200 -> "12"). Used to prefill money inputs from stored
// values. Negative/zero magnitudes are formatted without a sign for zero.
inline std::string cents_to_major(std::int64_t cents) {
    if (cents < 0) return {};
    const unsigned long long v = static_cast<unsigned long long>(cents);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%llu.%d%d",
                  static_cast<unsigned long long>(v / 100),
                  static_cast<int>((v % 100) / 10),
                  static_cast<int>(v % 10));
    std::string s(buf);
    // Trim trailing zeros: "12.30" -> "12.3", "12.00" -> "12".
    while (!s.empty() && s.back() == '0' && s.find('.') != std::string::npos)
        s.pop_back();
    while (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

// Case-insensitive substring test for the display-side type-ahead filter
// (ASCII; tolower via C locale is the established convention here).
inline bool contains_ci(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    if (hay.size() < needle.size()) return false;
    for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        bool ok = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(hay[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) { ok = false; break; }
        }
        if (ok) return true;
    }
    return false;
}

// One-line success/error message; no-op for empty text.
inline void msg_line(const std::string& text, bool error) {
    if (text.empty()) return;
    const ImVec4 color = error ? tok::error : tok::success;
    ImGui::TextColored(color, "%s", text.c_str());
}

// Wraps the surrounding BeginChild in a card surface (bordered, rounded).
inline void card_style_begin() {
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, tok::round_lg);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tok::child_bg);
    ImGui::PushStyleColor(ImGuiCol_Border, tok::border);
}
inline void card_style_end() {
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
}

// Consistent table chrome for every data grid on the app.
inline constexpr ImGuiTableFlags kTableFlags =
    ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
// Stage 23-3: smart-table flags — adds a sticky header and outer vertical
// scrolling (the table scrolls inside itself when it is taller than the space
// smart_table_height() allows, so the page itself does not scroll).
inline constexpr ImGuiTableFlags kSmartTableFlags =
    kTableFlags | ImGuiTableFlags_ScrollY;

// Stage 25-1: one DPI scale factor (set once at init from the display DPI,
// applied to style sizes via ScaleAllSizes and to fonts at load time). Pages
// call ui::px() for any remaining raw-pixel sizing value so it scales with the
// display; tokens that go through the style (padding, spacing) scale via the
// style itself.
float dpi_scale();
void set_dpi_scale(float s);
inline float px(float value) { return value * dpi_scale(); }

// Stage 25-2: bounded page body. Pages whose content can exceed a small or
// scaled viewport wrap their body in this child; the child scrolls inside
// itself while the page chrome (header, rail) stays pinned and ##page_content
// keeps NoScrollbar. One call pair per page, not a global page-scroll re-enable.
inline void BeginPageBody(const char* id) {
    ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, 0);
}
inline void EndPageBody() { ImGui::EndChild(); }

// Stage 23-3 / 24-4 / 25-3: content-driven table height. A table sized to its
// rows when the row count is small (no blank grid); once the rows exceed the
// space left in the content region it clamps to that space and the table
// scrolls internally. `reserve` leaves room for the panels that follow the
// table on the page (adjustment strip, export row, footer), so the page itself
// never scrolls; the reserve is itself clamped to <= 60% of the available
// height so a large reserve on a 720p viewport shrinks the table rather than
// collapsing it to zero.
inline ImVec2 smart_table_height(int rows, bool compact = false, float reserve = 0.0f) {
    const float row_h = tok::table_row_height * dpi_scale();
    const float chrome = (compact ? 44.0f : 52.0f) * dpi_scale();
    const float content_h = static_cast<float>(rows) * row_h + chrome;
    const float avail = ImGui::GetContentRegionAvail().y;
    float res = reserve * dpi_scale();
    const float max_res = avail * 0.6f;
    if (res > max_res) res = max_res;
    const float limit = avail - res;
    const float max_h = limit > 100.0f * dpi_scale() ? limit : 100.0f * dpi_scale();
    return ImVec2(0.0f, content_h < max_h ? content_h : max_h);
}

// Right-aligns a short string within the current (stretch) column. Call after
// AlignTextToFramePadding() when the column holds numeric data.
inline void right_text(const char* s) {
    const float avail = ImGui::GetContentRegionAvail().x;
    const float tw = ImGui::CalcTextSize(s).x;
    if (avail > tw) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - tw));
    ImGui::TextUnformatted(s);
}

// Section heading in the display face (Rubik when loaded, else the default
// face scaled up) so the type hierarchy is visible even without the fonts.
inline void section_heading(const char* text) {
    ImGui::Spacing();
    ScopedFont f(heading_font());
    const bool use_font = custom_fonts_loaded();
    if (!use_font) ImGui::SetWindowFontScale(1.15f);
    ImGui::SeparatorText(text);
    if (!use_font) ImGui::SetWindowFontScale(1.0f);
}

// Large display value (metric cards, cart TOTAL). Uses the display face and a
// color so the number reads as the primary data point. `scale` multiplies the
// base font size for the display size (1.6 ≈ 32px on the 20px heading face).
inline void big_text(const char* text, ImVec4 color, float scale = 1.6f) {
    ScopedFont f(heading_font());
    ImGui::SetWindowFontScale(scale);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::SetWindowFontScale(1.0f);
}

// Tabular numeric text (right-aligned): uses the tabular-friendly body/mono
// face when custom fonts are loaded, else the default face.
inline void numeric_text(const char* s, ImVec4 color = ImVec4(0, 0, 0, 0)) {
    // color.w == 0 means "inherit the current text color".
    const bool had_color = (color.w > 0.0f);
    if (had_color) ImGui::PushStyleColor(ImGuiCol_Text, color);
    ScopedFont f(mono_font());
    right_text(s);
    if (had_color) ImGui::PopStyleColor();
}

// ---------------------------------------------------------------------------
// State components: every page renders the same four states consistently.
// Each is a bordered card with a colored left accent bar + title (+ detail),
// so the state is never conveyed by color alone (title text is present).
// ---------------------------------------------------------------------------
// A bordered card with a colored left accent bar + a title and optional
// detail. Auto-sizes to its text so long repository error messages wrap
// instead of clipping. The state is never conveyed by color alone — the title
// text is always present.
inline void state_banner(const char* title, const char* detail, ImVec4 accent) {
    ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, tok::round_lg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(tok::space_lg, tok::space_md));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tok::card);
    ImGui::PushStyleColor(ImGuiCol_Border, accent);
    // Stage 24-4: size the banner to its text (not the rest of the page). A
    // BeginChild(ImVec2(0,0)) fills the remaining height and pushed the
    // footer/as_of line off the bottom on pages with a short empty state.
    const float bh = ImGui::GetTextLineHeight() * ((detail && detail[0]) ? 3.0f : 2.0f) +
                     ImGui::GetStyle().ItemSpacing.y + 2.0f * tok::space_md;
    ImGui::BeginChild("##statebanner", ImVec2(0.0f, bh), true, ImGuiWindowFlags_NoScrollbar);
    ImGui::Indent(6.0f);   // room for the left accent bar
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    if (detail && detail[0]) {
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text);
        ImGui::TextUnformatted(detail);
        ImGui::PopStyleColor();
    }
    ImGui::Unindent(6.0f);
    ImGui::EndChild();
    // Accent strip down the child's left edge (drawn on the parent drawlist).
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(a.x, a.y), ImVec2(a.x + 3.0f, b.y), ImColor(accent));
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

// No data matches the current filters / selection.
inline void empty_state(const char* title, const char* detail = nullptr) {
    state_banner(title, detail, tok::text_dim);
}

// A query failed; the message comes from the repository exception.
inline void error_state(const char* message) {
    state_banner("Something went wrong", message, tok::error);
}

// The current user lacks the role for this action (mirrors the data-layer
// PermissionDenied; the repository still enforces it).
inline void perm_denied(const char* action) {
    state_banner("Manager only",
                 (action && action[0]) ? action : "This action requires the Manager role.",
                 tok::warning);
}

// Loading / refreshing indicator. `active` should reflect the actual query
// state (see App::note_refresh) — for a synchronous local database this is
// brief and honest, never a fake delay.
inline void loading_indicator(bool active, const char* label) {
    if (!active) return;
    ImGui::PushStyleColor(ImGuiCol_Text, tok::info);
    ImGui::TextUnformatted(label ? label : "Refreshing…");
    ImGui::PopStyleColor();
}

// ---------------------------------------------------------------------------
// Stage 21 layout primitives (light SaaS direction). Everything here is pure
// display/layout: no domain logic, no *_cents math.
// ---------------------------------------------------------------------------

// Card container: a white rounded, 1px-bordered child with card_padding inside.
// BeginCard pushes the caller out of the card with EndCard. Give each card a
// unique `id`; `height` 0 = fit content, or pass a fixed height.
// Stage 23-1b: unique per-draw child ID for the card helpers. Each call gets a
// monotonic suffix so four cards in one table row (Reports/Dashboard) never
// hash to the same ImGui ID ("2 visible items with conflicting ID").
inline int next_card_id() {
    static int n = 0;
    return ++n;
}

// Stage 23-4: shared small modal wrapper for the add/edit forms. Width is
// clamped to the display (min(fixed width, 45% of the viewport)) and height
// sizes to the fields via AlwaysAutoResize; always centered when it appears.
inline bool BeginSmallModal(const char* id, float width = 480.0f) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 display = io.DisplaySize;
    // Stage 24-1: centre on the MAIN VIEWPORT with a 0.5/0.5 pivot (without
    // the pivot the window is anchored top-left at the centre point, so half
    // of it lands past the right/bottom edge) and re-centre every frame while
    // the popup is open, so reopening never keeps a stale position.
    const ImVec2 center(ImGui::GetMainViewport()->Pos.x + display.x * 0.5f,
                        ImGui::GetMainViewport()->Pos.y + display.y * 0.5f);
    float w = width;
    if (display.x > 0.0f && w > display.x * 0.45f) w = display.x * 0.45f;
    const bool was_open = ImGui::IsPopupOpen(id);
    if (!was_open) ImGui::OpenPopup(id);
    // Position/size must be set immediately before BeginPopupModal.
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, 0.0f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(tok::card_radius));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(px(tok::card_padding), px(tok::card_padding)));
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PopStyleVar(2);
        return false;
    }
    return true;
}
inline void EndSmallModal() {
    ImGui::EndPopup();
    ImGui::PopStyleVar(2);
}

inline void BeginCard(const char* id, const ImVec2& size = ImVec2(0.0f, 0.0f)) {
    // Stage 23-1b: unique ID per call even when the caller reuses a literal id
    // (e.g. Dashboard's hero row draws BeginCard("##hero") four times).
    // Stage 24-4: a zero-size card auto-heights to its content instead of
    // filling the remaining page height (and stretching the row).
    char cid[64];
    std::snprintf(cid, sizeof cid, "%s#%d", id, next_card_id());
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, px(tok::card_radius));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(px(tok::card_padding), px(tok::card_padding)));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tok::card);
    ImGui::PushStyleColor(ImGuiCol_Border, tok::border);
    ImGui::BeginChild(cid, size,
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding |
                          (size.y == 0.0f ? ImGuiChildFlags_AutoResizeY : 0));
}
inline void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

// Section header: primary text with an accent tick + a hairline under it.
inline void SectionHeader(const char* title) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::Separator();
}

// Stage 23-2: primary action button — solid blue fill, white text, rounded
// 6px. Use only for the handful of primary actions (Sign in, Complete sale,
// create/save). Never used inside ConfirmDialog (its seam is untouched).
inline bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f)) {
    // Disabled state: ImGui's BeginDisabled dims PushStyleColor values in
    // 1.91 (PushStyleColor honors StyleDisabledAlpha), so the same helper is
    // used for enabled and disabled primary actions.
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, tok::btn_radius);
    ImGui::PushStyleColor(ImGuiCol_Button, tok::accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, tok::accent_hi);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, tok::accent_lo);
    ImGui::PushStyleColor(ImGuiCol_Text, tok::on_accent);
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();
    return clicked;
}

// Small pill with an optional arrow glyph. `passive` renders a neutral pill
// (no change / baselines). The text is always present, never color-only.
inline void DeltaBadge(const char* text, bool up, bool passive = false) {
    const ImVec4 fg  = passive ? tok::neutral : (up ? tok::success : tok::error);
    const ImVec4 bg  = passive ? tok::neutral_bg : (up ? tok::ok_bg : tok::danger_bg);
    char label[64];
    if (passive) std::snprintf(label, sizeof label, "%s", text ? text : "");
    else         std::snprintf(label, sizeof label, "%s %s", up ? "+" : "-", text ? text : "");
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(tok::round_xl));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(tok::space_md), px(2.0f)));
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, fg);
    ImGui::Button(label);
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
}

// A hero KPI: muted label, large value, optional delta badge and sub-line.
// `delta_text` may be null; `accent` colors the value.
inline void KpiMetric(const char* label, const char* value, ImVec4 accent,
                      const char* delta_text = nullptr, bool delta_up = true,
                      bool delta_passive = false, const char* sub = nullptr) {
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    big_text(value, accent, 1.7f);
    if (delta_text && delta_text[0]) {
        ImGui::Spacing();
        DeltaBadge(delta_text, delta_up, delta_passive);
    }
    if (sub && sub[0]) {
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
        ImGui::TextUnformatted(sub);
        ImGui::PopStyleColor();
    }
}

// A label/value row (e.g. Tender, Change, Metric summary): label left in
// secondary text, value right-aligned.
inline void MetricRow(const char* label, const char* value, ImVec4 value_color) {
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, value_color);
    right_text(value);
    ImGui::PopStyleColor();
}

// Compact horizontal bar: 0..1 fraction of the available width, drawn with the
// window draw list using token colors. `value_label` (optional) sits right of
// the bar when `frac` < 0.8, otherwise is right-aligned over the bar.
inline void ProgressBarCompact(float frac, ImVec4 fill, const char* label = nullptr,
                               float width_override = 0.0f) {
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    const float avail = width_override > 0.0f ? width_override
                                              : ImGui::GetContentRegionAvail().x;
    const float bar_w = avail;
    const float h = tok::compact_bar_height;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + bar_w, p.y + h), ImColor(tok::muted), h * 0.5f);
    if (frac > 0.0f) {
        dl->AddRectFilled(p, ImVec2(p.x + bar_w * frac, p.y + h), ImColor(fill), h * 0.5f);
    }
    ImGui::Dummy(ImVec2(bar_w, h));
    if (label && label[0]) {
        const char* text = label;
        const float tw = ImGui::CalcTextSize(text).x;
        const ImU32 tc = ImGui::GetColorU32(tok::text_dim);
        if (frac < 0.8f && bar_w - bar_w * frac > tw + tok::space_md) {
            dl->AddText(ImVec2(p.x + bar_w * frac + tok::space_md,
                                p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                         tc, text);
        } else {
            dl->AddText(ImVec2(p.x + bar_w - tw - tok::space_md,
                                p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                         tc, text);
        }
    }
}

// Small colored status dot (draw-list circle). Never color-only: callers pair
// it with a text label via StatusDotLabel or their own text.
inline void StatusDot(ImVec4 color, float radius = 4.0f) {
    const float sz = radius * 2.0f + 2.0f;
    const float off = (ImGui::GetTextLineHeight() - sz) * 0.5f;
    if (off > 0.0f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + off);
    const ImVec2 q = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(q.x + sz * 0.5f, q.y + sz * 0.5f), radius, ImColor(color), 12);
    ImGui::Dummy(ImVec2(sz, sz));
}

// StatusDot + label on the same line (no color-only state).
inline void StatusDotLabel(ImVec4 color, const char* label, ImVec4 text_color) {
    StatusDot(color);
    ImGui::SameLine(0.0f, tok::space_sm);
    ImGui::PushStyleColor(ImGuiCol_Text, text_color);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
}

// Maps a sale status string to its dot color + text color (tokens only).
inline ImVec4 sale_status_color(const std::string& status) {
    if (status == "COMPLETED") return tok::success;
    if (status == "VOIDED")    return tok::error;
    if (status == "REFUNDED")  return tok::neutral;
    return tok::neutral;
}

// Header-bar slots for the shell (Stage 21 theme-2). A slot is a named region
// inside the top header bar; pages/the shell fill it between SlotBegin/SlotEnd.
inline void HeaderSlotBegin(const char* id, float width = 0.0f) {
    ImGui::PushID(id);
    ImGui::BeginGroup();
    (void)width;
}
inline void HeaderSlotEnd() {
    ImGui::EndGroup();
    ImGui::PopID();
}

// Left-rail navigation row inside the shell's rail child. Returns true when
// clicked; draws an accent text + 3px accent bar when selected, and honours
// BeginDisabled() so manager-only entries are visibly unavailable. The text is
// always the label, so selection is never conveyed by color alone.
inline bool nav_item(const char* label, bool selected) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, tok::round_sm);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(tok::space_md, tok::space_sm));
    ImGui::PushStyleColor(ImGuiCol_Button, selected ? tok::frame_hover : tok::child_bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, tok::frame_hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, tok::frame_active);
    ImGui::PushStyleColor(ImGuiCol_Text, selected ? tok::accent : tok::text);
    const bool clicked = ImGui::Button(label, ImVec2(-1.0f, 0.0f));
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
    if (selected) {
        const ImVec2 a = ImGui::GetItemRectMin();
        const ImVec2 b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled(
            ImVec2(a.x, a.y), ImVec2(a.x + 3.0f, b.y), ImColor(tok::accent));
    }
    return clicked;
}

// A collapsible rail group header ("Goods", "Catalog", ...).
inline bool nav_group(const char* group, bool* open) {
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
    const bool toggled = ImGui::CollapsingHeader(group, open,
                                                 ImGuiTreeNodeFlags_None);
    ImGui::PopStyleColor();
    return toggled;
}

// A compact status badge (pilled) for row-level state such as COMPLETED /
// VOIDED. `fill` is the pill background and `text` its label color — the state
// is never conveyed by color alone (the label text is always present).
inline void state_badge(const char* label, ImVec4 fill,
                        ImVec4 text = tok::on_accent) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(tok::round_xl));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(tok::space_md), px(2.0f)));
    ImGui::PushStyleColor(ImGuiCol_Button, fill);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, fill);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, fill);
    ImGui::PushStyleColor(ImGuiCol_Text, text);
    ImGui::Button(label);
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
}
// A KPI card (label, big value, optional sub-line). Render inside a table cell
// so the page can lay the cards out on a row.
inline void metric_card(const char* label, const char* value,
                        const char* sub = nullptr, ImVec4 accent = tok::accent) {
    char cid[32];
    std::snprintf(cid, sizeof cid, "##metriccard%d", next_card_id());
    card_style_begin();
    // Stage 24-4: auto-height card; BeginChild(0,0) would fill the remaining
    // window height and stretch the KPI row to the bottom of the page.
    ImGui::BeginChild(cid, ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    big_text(value, accent, 1.7f);
    if (sub && sub[0]) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted(sub);
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    card_style_end();
}

// A thin, right-aligned "data as of" status (truthful refresh age).
inline void as_of(const char* iso_hms_utc) {
    // Stage 21 (1x-theme-6): the stamp is the UTC wall clock; the business
    // date prefix comes from the single Stage 20 boundary, and the caption
    // says UTC explicitly so the clock label is unambiguous.
    if (!iso_hms_utc || !iso_hms_utc[0]) return;
    char line[128];
    std::snprintf(line, sizeof line, "Data as of %s  (UTC)", iso_hms_utc);
    const float avail = ImGui::GetContentRegionAvail().x;
    const float w = ImGui::CalcTextSize(line).x;
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail > w ? (avail - w) : 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
    ImGui::TextUnformatted(line);
    ImGui::PopStyleColor();
}

} // namespace pos::ui::ui
