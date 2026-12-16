// Checkout page: scan/search, cart, totals, tender and receipt preview.
//
// Stage 6 layout: a two-column register. Left column = scan/search, match
// picker and the cart; right column = the totals card, tender and the
// prominent "Complete sale" CTA, plus the receipt preview after a sale.
// All money math stays in App (compute_totals / complete_sale); this file only
// renders state and forwards presses. Money inputs are KSh major units at the
// UI boundary (5.50 -> 550 stored minor units); quantities are whole units.
#include "ui/App.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "ui/ui_common.h"

namespace pos::ui {
namespace {

// Numeric order matches the DB checks (sales.tender_type) and the receipt.
// ON_ACCOUNT is a UI-only tender: it records sales.credit_customer_id and keeps
// tender_type = 'CASH', so no new CHECK value is needed.
const char* const kTenders[] = {"CASH", "CARD", "MOBILE_MONEY", "On account"};
constexpr int kTenderOnAccount = 3;

// Stage 26.1: the totals' tax row is labelled with the cart's own rate. A
// single-rate cart shows that rate ("Zero-rated" / "VAT 16%"); a mixed cart
// shows the generic "VAT" (each cart line carries its own label).
std::string vat_total_label(const std::vector<CartLine>& cart) {
    if (cart.empty()) return "VAT";
    const std::int64_t first = cart.front().tax_rate_bps;
    for (const auto& l : cart)
        if (l.tax_rate_bps != first) return "VAT";
    return ui::tax_label(first);
}

} // namespace

void draw_checkout_page(App& app) {
    using namespace ui;

    // Stage 26.2: keep the in-memory stock cache fresh for the type-ahead and
    // the quick-pick fallback. The same existing read the Inventory page uses,
    // triggered once per navigation via the dirty flag — never per keystroke.
    if (app.stock_dirty_) app.refresh_stock();

    // Stage 26.2: the discount input is KSh major units; a malformed value
    // shows as 0 in the preview (complete_sale refuses it with a message).
    const auto disc_preview = ui::major_to_cents(app.discount_buf_);
    const App::Totals totals =
        App::compute_totals(app.cart_,
                            disc_preview ? std::max<std::int64_t>(0, *disc_preview) : 0);
    // Display-only change preview for CASH; complete_sale() recomputes it
    // authoritatively from the repository. Integer minor units.
    std::int64_t preview_change = 0;
    if (app.tender_index_ == 0) {
        const auto tend_preview = ui::major_to_cents(app.tendered_buf_);
        const std::int64_t tendered =
            tend_preview ? std::max<std::int64_t>(0, *tend_preview) : 0;
        preview_change = std::max<std::int64_t>(0, tendered - totals.grand);
    }

    // Two columns: work area (left) + payment rail (right).
    if (ImGui::BeginTable("##checkout_split", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("##left", ImGuiTableColumnFlags_WidthStretch, 0.64f);
        ImGui::TableSetupColumn("##right", ImGuiTableColumnFlags_WidthStretch, 0.36f);

        // ------------------------------------------------------------------
        // LEFT: scan / search + cart
        // ------------------------------------------------------------------
        ImGui::TableNextColumn();
        // Stage 25-2: the left work area (scan/search + quick-pick + cart) is a
        // bounded scrolling child so at 150% DPI / 720p it scrolls internally;
        // the right payment column (totals, Complete sale) stays pinned.
        ImGui::BeginChild("##checkout_left", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, 0);
        ui::section_heading("Scan & search");

        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##barcode", "Scan barcode or type SKU (Enter)",
                                     app.barcode_buf_, sizeof app.barcode_buf_,
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
            app.submit_code(app.barcode_buf_);
        }
        ImGui::SameLine();
        if (ImGui::Button("Add")) app.submit_code(app.barcode_buf_);

        ImGui::Spacing();
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##search", "Search by name or SKU (Enter)",
                                     app.search_buf_, sizeof app.search_buf_,
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
            app.submit_code(app.search_buf_);
        }
        ImGui::SameLine();
        if (ImGui::Button("Search")) app.submit_code(app.search_buf_);

        // Match picker (ambiguous search) or the "no match" error state.
        if (!app.search_results_.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::Text("%d matches — click one to add:", static_cast<int>(app.search_results_.size()));
            ImGui::PopStyleColor();
            ImGui::BeginChild("##search_results", ImVec2(0.0f, tok::pane_picker_h), true);
            for (const auto& p : app.search_results_) {
                ImGui::PushID(static_cast<int>(p.id));
                char price_buf[32];
                char label[224];
                std::snprintf(label, sizeof label, "%s   [%s]   %s",
                              p.name.c_str(), p.sku.c_str(),
                              money_buf(price_buf, p.selling_price_cents));
                if (ImGui::Selectable(label, false, ImGuiSelectableFlags_NoAutoClosePopups))
                    app.add_to_cart(p);
                ImGui::PopID();
            }
            ImGui::EndChild();
        } else if (app.checkout_error_ &&
                   app.checkout_message_.find("No product matches") != std::string::npos) {
            empty_state("No product found", app.checkout_message_.c_str());
        }

        // Stage 26.2: cached type-ahead under the MANUAL search box. Per
        // keystroke it filters the in-memory stock cache (zero repository
        // calls; the same cache the quick-pick tiles use). Selecting a row
        // goes through the existing add_to_cart path. The barcode field above
        // keeps its own focus and Enter terminator — type-ahead never touches
        // it, so the scanner flow is unchanged. An empty query hides the list
        // (it is recomputed every frame, so it clears with the query).
        {
            const std::string q = ui::trim_copy(app.search_buf_);
            if (!q.empty()) {
                const std::vector<pos::db::ProductStock> matches =
                    app.checkout_typeahead(q);
                if (!matches.empty()) {
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                    ImGui::Text("Type-ahead — click one to add:");
                    ImGui::PopStyleColor();
                    ImGui::BeginChild("##typeahead", ImVec2(0.0f, tok::pane_picker_h), true);
                    for (const auto& r : matches) {
                        ImGui::PushID(static_cast<int>(r.product.id));
                        char price_buf[32];
                        char label[256];
                        std::snprintf(label, sizeof label, "%s   [%s]   %s   ·  stock %lld",
                                      r.product.name.c_str(), r.product.sku.c_str(),
                                      money_buf(price_buf, r.product.selling_price_cents),
                                      static_cast<long long>(r.quantity_on_hand));
                        if (ImGui::Selectable(label, false, ImGuiSelectableFlags_NoAutoClosePopups))
                            app.add_to_cart(r.product);
                        ImGui::PopID();
                    }
                    ImGui::EndChild();
                }
            }
        }

        // ---- Quick pick (Stage 23-5) -------------------------------------
        // Tappable tiles above the cart. Source: the dashboard's top-sellers
        // read already fetched in refresh_dashboard() (dash_top_items_, 14-day
        // window); when there is no sales history yet, fall back to the most
        // stocked items from stock_rows_ (existing inventory read). Clicking a
        // tile goes through the SAME existing lookup + add_to_cart path as a
        // barcode scan (submit_code with the SKU); no new repository call.
        ImGui::Spacing();
        ui::section_heading("Quick pick");
        if (app.dash_top_items_.empty() && app.stock_rows_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted("No products to show yet.");
            ImGui::PopStyleColor();
        } else {
            // Build the tile list (sku, name, price hint) from whichever source
            // has data; dash_top_items_ carries sku/name/units/revenue; the
            // inventory fallback needs sku -> product for the name/price.
            struct Pick { std::string sku, name; std::int64_t price_cents; };
            std::vector<Pick> picks;
            if (!app.dash_top_items_.empty()) {
                for (const auto& t : app.dash_top_items_) {
                    Pick p;
                    p.sku = t.sku;
                    p.name = t.name;
                    p.price_cents = 0;
                    if (auto prod = app.products_.find_by_sku(t.sku))
                        p.price_cents = prod->selling_price_cents;
                    picks.push_back(p);
                }
            } else {
                // Most stocked first; cap at 6.
                std::vector<const pos::db::ProductStock*> sorted;
                for (const auto& r : app.stock_rows_)
                    if (r.product.is_active) sorted.push_back(&r);
                std::sort(sorted.begin(), sorted.end(),
                          [](const pos::db::ProductStock* a, const pos::db::ProductStock* b) {
                              return a->quantity_on_hand > b->quantity_on_hand;
                          });
                if (sorted.size() > 6) sorted.resize(6);
                for (const auto* r : sorted) {
                    Pick p;
                    p.sku = r->product.sku;
                    p.name = r->product.name;
                    p.price_cents = r->product.selling_price_cents;
                    picks.push_back(p);
                }
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_faint);
                ImGui::TextUnformatted("Popular items appear here after sales.");
                ImGui::PopStyleColor();
            }
            if (ImGui::BeginTable("##quick_pick", 3, ImGuiTableFlags_SizingStretchProp)) {
                for (int c = 0; c < 3; ++c)
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
                int col = 0;
                for (const auto& pk : picks) {
                    if (col == 0) ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::PushID(pk.sku.c_str());
                    char price_buf[32];
                    const char* price = pk.price_cents > 0
                                            ? money_buf(price_buf, pk.price_cents)
                                            : "";
                    char label[160];
                    if (price[0]) std::snprintf(label, sizeof label, "%s\n%s", pk.name.c_str(), price);
                    else          std::snprintf(label, sizeof label, "%s", pk.name.c_str());
                    if (ImGui::Button(label, ImVec2(-1.0f, 0.0f))) {
                        std::snprintf(app.barcode_buf_, sizeof app.barcode_buf_, "%s", pk.sku.c_str());
                        app.submit_code(app.barcode_buf_);
                    }
                    ImGui::PopID();
                    if (++col == 3) col = 0;
                }
                ImGui::EndTable();
            }
        }

        ImGui::Spacing();
        ui::section_heading("Cart");
        if (app.cart_.empty()) {
            ui::empty_state("Cart is empty",
                            "Scan a barcode or search to add items.");
        } else {
            int remove_index = -1;
            // Stage 24-2: the cart list gets the remaining vertical space of the
            // page (the totals/tender block on the right is pinned at the top of
            // its column) and scrolls inside itself, so the page never scrolls.
            const float cart_avail = ImGui::GetContentRegionAvail().y - 8.0f;
            const int cart_rows = static_cast<int>(app.cart_.size());
            const float cart_h = std::min(static_cast<float>(cart_rows) * ui::tok::table_row_height + 52.0f,
                                          cart_avail > 100.0f ? cart_avail : 100.0f);
            if (ImGui::BeginTable("##cart", 5, ui::kSmartTableFlags, ImVec2(0.0f, cart_h))) {
                ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch, 3.0f);
                ImGui::TableSetupColumn("Qty", ImGuiTableColumnFlags_WidthFixed, 150.0f);
                ImGui::TableSetupColumn("Unit", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                ImGui::TableSetupColumn("Line", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 78.0f);
                ImGui::TableHeadersRow();

                for (std::size_t i = 0; i < app.cart_.size(); ++i) {
                    CartLine& l = app.cart_[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();

                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(l.name.c_str());
                    if (!l.brand.empty()) {
                        ImGui::SameLine();
                        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                        ImGui::Text("· %s", l.brand.c_str());
                        ImGui::PopStyleColor();
                    }
                    ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                    // Stage 26.1: the line's own tax label (Zero-rated / VAT 16%).
                    ImGui::Text("%s  ·  %s  ·  %s", l.sku.c_str(), l.unit_type.c_str(),
                                ui::tax_label(l.tax_rate_bps).c_str());
                    ImGui::PopStyleColor();

                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("-")) l.quantity = std::max<std::int64_t>(1, l.quantity - 1);
                    ImGui::SameLine();
                    char qty_buf[24];
                    std::snprintf(qty_buf, sizeof qty_buf, "%lld %s",
                                  static_cast<long long>(l.quantity), l.unit_type.c_str());
                    ImGui::TextUnformatted(qty_buf);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+")) ++l.quantity;

                    ImGui::TableNextColumn();
                    char unit_buf[32];
                    ImGui::TextUnformatted(money_buf(unit_buf, l.unit_price));

                    ImGui::TableNextColumn();
                    char line_buf[32];
                    ImGui::TextUnformatted(money_buf(line_buf, l.unit_price * l.quantity));

                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("Remove")) remove_index = static_cast<int>(i);

                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (remove_index >= 0 && remove_index < static_cast<int>(app.cart_.size()))
                app.cart_.erase(app.cart_.begin() + remove_index);
        }

        ImGui::EndChild();   // ##checkout_left

        // ------------------------------------------------------------------
        // RIGHT: totals + payment + receipt
        // ------------------------------------------------------------------
        ImGui::TableNextColumn();
        // Stage 25-2: the payment column is a bounded child sized to the
        // available height; it scrolls inside itself only when the viewport is
        // too short for the totals + CTA (e.g. 720p at 150% DPI). At 720p/1080p
        // at 100% the whole block including Complete sale is visible without
        // scrolling; the page itself never scrolls.
        ImGui::BeginChild("##checkout_right", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, 0);
        ui::section_heading("Payment");

        ui::card_style_begin();
        // Stage 24-2: auto-height card (a plain BeginChild(0,0) fills the
        // remaining page height and stretched the checkout_split row, making
        // the page scroll).
        ImGui::BeginChild("##totals", ImVec2(0.0f, 0.0f),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                              ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::Indent(tok::space_lg);

        ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
        ImGui::TextUnformatted("Discount (KSh)");
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::InputTextWithHint("##discount", "KSh, e.g. 5.50",
                                 app.discount_buf_, sizeof app.discount_buf_);
        // Stage 26.2: per-field clear (the cart's Clear cart covers the cart only).
        ImGui::SameLine();
        if (ImGui::Button("##clear_discount")) {
            app.discount_buf_[0] = '0';
            app.discount_buf_[1] = '\0';
        }
        ImGui::SetItemTooltip("Clear the discount");

        char amount_buf[32];
        ImGui::Spacing();
        if (ImGui::BeginTable("##total_lines", 2,
                              ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted("Subtotal");
            ImGui::TableNextColumn(); right_text(money_buf(amount_buf, totals.subtotal));
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted("Discount");
            ImGui::TableNextColumn();
            char disc_buf[32];
            std::snprintf(disc_buf, sizeof disc_buf, "-%s",
                          money_buf(amount_buf, totals.discount));
            right_text(disc_buf);
            ImGui::TableNextRow();
            // Stage 26.1: the tax row is labelled by the cart's rate
            // ("Zero-rated" / "VAT 16%"); a mixed-rate cart shows "VAT".
            ImGui::TableNextColumn(); ImGui::TextUnformatted(vat_total_label(app.cart_).c_str());
            ImGui::TableNextColumn(); right_text(money_buf(amount_buf, totals.tax));
            ImGui::PopStyleColor();
            ImGui::EndTable();
        }

        ImGui::Separator();
        ImGui::TextUnformatted("Total");
        big_text(money_buf(amount_buf, totals.grand), tok::accent, 1.7f);

        if (app.tender_index_ == 0 && app.cart_.size() > 0 && preview_change > 0) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted("Change due");
            ImGui::PopStyleColor();
            big_text(money_buf(amount_buf, preview_change), tok::success, 1.4f);
        }
        ImGui::Unindent(tok::space_lg);
        ImGui::EndChild();
        ui::card_style_end();

        ImGui::Spacing();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::Combo("Tender##checkout", &app.tender_index_, kTenders, IM_ARRAYSIZE(kTenders));
        if (app.tender_index_ == 0) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted("Tendered (KSh)");
            ImGui::PopStyleColor();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##tendered", "KSh, e.g. 5.50",
                                     app.tendered_buf_, sizeof app.tendered_buf_);
            // Stage 26.2: per-field clear (the cart's Clear cart covers the cart only).
            ImGui::SameLine();
            if (ImGui::Button("##clear_tendered")) app.tendered_buf_[0] = '\0';
            ImGui::SetItemTooltip("Clear the tendered amount");
        } else {
            app.tendered_buf_[0] = '\0';
        }
        if (app.tender_index_ == kTenderOnAccount) {
            // Credit: the sale is booked against a customer's account.
            std::vector<std::string> cust_names{"Choose customer…"};
            for (const auto& c : app.customer_rows_)
                if (c.is_active) cust_names.push_back(c.name);
            std::vector<const char*> cust_ptrs;
            for (const auto& n : cust_names) cust_ptrs.push_back(n.c_str());
            if (app.charge_customer_index_ >= static_cast<int>(cust_ptrs.size()))
                app.charge_customer_index_ = 0;
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
            ImGui::TextUnformatted("Charge to account");
            ImGui::PopStyleColor();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##charge_customer", &app.charge_customer_index_,
                         cust_ptrs.data(), static_cast<int>(cust_ptrs.size()));
            if (app.charge_customer_index_ > 0) {
                const auto& c = app.customer_rows_[app.charge_customer_index_ - 1];
                char bal_buf[32], lim_buf[32];
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                ImGui::Text("Balance %s of limit %s",
                            money_buf(bal_buf, c.balance_cents),
                            c.credit_limit_cents == 0 ? "no credit"
                                                      : money_buf(lim_buf, c.credit_limit_cents));
                ImGui::PopStyleColor();
            }
        }

        ImGui::Spacing();
        ImGui::BeginDisabled(app.cart_.empty() || !app.current_user_);
        // Stage 25-2: compact CTA padding (space_md, not space_lg) so the
        // payment column fits a 720p viewport at 150% DPI without scrolling.
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(tok::space_md, tok::space_md));
        if (PrimaryButton("Complete sale", ImVec2(-1.0f, 0.0f))) app.complete_sale();
        app.last_complete_sale_rect_max_ = ImGui::GetItemRectMax();
        ImGui::PopStyleVar();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(app.cart_.empty());
        if (ImGui::Button("Clear cart")) {
            app.cart_.clear();
            app.search_results_.clear();
            app.search_buf_[0] = '\0';  // Stage 26.2: drop the type-ahead query too
            app.discount_buf_[0] = '0';
            app.discount_buf_[1] = '\0';
            app.receipt_text_.clear();
            app.clear_post_sale();
        }
        // Stage 26.2: the button is disabled while the cart is empty — say so.
        ImGui::SetItemTooltip("Clear the cart, search, discount and receipt preview "
                              "(disabled while the cart is empty)");
        ImGui::EndDisabled();

        if (!app.checkout_message_.empty()) {
            ImGui::Spacing();
            msg_line(app.checkout_message_, app.checkout_error_);
        }

        // ---- Stage 21: post-sale panel ------------------------------------
        // Persists until "New sale" (the cart has already cleared on
        // completion, so the next scan starts a fresh sale in the cart while
        // this receipt summary stays on screen for verification / reprint).
        if (app.post_sale_.visible) {
            const App::PostSalePanel& ps = app.post_sale_;
            ImGui::Spacing();
            ui::section_heading("Sale completed");
            bool new_sale = false;
            if (ImGui::Button("New sale")) new_sale = true;
            ImGui::SameLine();
            if (ImGui::Button("Print receipt")) app.print_last_receipt();
            ImGui::SameLine();
            if (ImGui::Button("Reprint")) app.print_last_receipt();
            ImGui::SameLine();
            if (ImGui::Button(ps.show_receipt_text ? "Hide receipt" : "View receipt"))
                app.post_sale_.show_receipt_text = !app.post_sale_.show_receipt_text;
            if (!app.print_message_.empty()) {
                ImGui::SameLine();
                msg_line(app.print_message_, app.print_error_);
            }
            if (new_sale) {
                app.clear_post_sale();
            } else {
                ui::BeginCard("##post_sale");
                char b1[32], b2[32];
                ImGui::PushStyleColor(ImGuiCol_Text, tok::text_dim);
                ImGui::Text("Receipt %s  ·  %s  ·  Cashier %s",
                            ps.receipt_no.c_str(), ps.created_at.c_str(),
                            ps.cashier.c_str());
                ImGui::PopStyleColor();
                ImGui::Spacing();
                if (ImGui::BeginTable("##ps_lines", 5, ui::kTableFlags)) {
                    ImGui::TableSetupColumn("SKU", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                    ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("Qty", ImGuiTableColumnFlags_WidthFixed, 60.0f);
                    ImGui::TableSetupColumn("Unit", ImGuiTableColumnFlags_WidthFixed, 56.0f);
                    ImGui::TableSetupColumn("Line", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                    ImGui::TableHeadersRow();
                    for (const auto& l : ps.lines) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn(); ImGui::TextUnformatted(l.sku.c_str());
                        ImGui::TableNextColumn(); ImGui::TextUnformatted(l.name.c_str());
                        ImGui::TableNextColumn();
                        numeric_text(std::to_string(l.quantity).c_str());
                        ImGui::TableNextColumn(); ImGui::TextUnformatted(l.unit.c_str());
                        ImGui::TableNextColumn();
                        numeric_text(ui::money_buf(b1, l.line_total_cents));
                    }
                    ImGui::EndTable();
                }
                ImGui::Spacing();
                ui::MetricRow("Subtotal", ui::money_buf(b1, ps.subtotal_cents), tok::text);
                ui::MetricRow("Discount", ui::money_buf(b1, ps.discount_cents), tok::text);
                // Stage 26.1: "VAT" — the UI-side label for the tax row
                // (receipt bytes are untouched; the receipt-side label is 26.5).
                ui::MetricRow("VAT", ui::money_buf(b1, ps.tax_cents), tok::text);
                ui::MetricRow("Grand total", ui::money_buf(b1, ps.grand_total_cents), tok::accent);
                ui::MetricRow("Tender", ps.tender_type.c_str(), tok::text);
                if (ps.tendered_cents != 0)
                    ui::MetricRow("Tendered", ui::money_buf(b1, ps.tendered_cents), tok::text);
                ui::MetricRow("Change", ui::money_buf(b2, ps.change_cents), tok::success);
                if (ps.show_receipt_text && !app.receipt_text_.empty()) {
                    ImGui::Spacing();
                    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, tok::card_radius);
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, tok::muted);
                    ImGui::BeginChild("##receipt", ImVec2(0.0f, tok::pane_receipt_h), true);
                    ImGui::TextUnformatted(app.receipt_text_.c_str());
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                    ImGui::PopStyleVar();
                }
                ui::EndCard();
            }
        }

        ImGui::EndChild();   // ##checkout_right
        ImGui::EndTable();   // checkout_split
    }
}

} // namespace pos::ui
