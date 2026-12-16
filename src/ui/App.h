#pragma once

#include <SDL.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/ElectricalProduct.h"
#include "core/Product.h"
#include "db/AuditLogRepository.h"
#include "db/CategoryRepository.h"
#include "db/CustomerRepository.h"
#include "db/DatabaseManager.h"
#include "db/DueReminderRepository.h"
#include "db/ExpenseRepository.h"
#include "db/PaymentRepository.h"
#include "db/ProductRepository.h"
#include "db/PurchaseOrderRepository.h"
#include "db/ReportsRepository.h"
#include "db/ReversalRepository.h"
#include "db/SalesRepository.h"
#include "db/LocationRepository.h"
#include "db/SettingsRepository.h"
#include "db/ShopSettings.h"
#include "db/SupplierBillRepository.h"
#include "db/SupplierRepository.h"
#include "db/TransferRepository.h"
#include "db/UserRepository.h"
#include "hardware/BarcodeScanner.h"
#include "hardware/ReceiptFormatter.h"
#include "ui/confirm_dialog.h"

namespace pos::ui {

// One cart line held by the App; prices are integer cents from `products`.
struct CartLine {
    std::int64_t product_id   = 0;
    std::int64_t quantity     = 0;
    std::int64_t unit_price   = 0;   // cents, from products table
    std::int64_t unit_cost    = 0;   // cents
    std::int64_t tax_rate_bps = 0;   // basis points
    std::string  sku;
    std::string  name;
    std::string  unit_type = "PCS";   // shown as the line's unit
    std::string  brand;
};

// Product editor form (create and edit share it). Integer fields are edited as
// text buffers so a partially typed value never becomes 0 unexpectedly.
struct ProductForm {
    bool         visible      = false;
    std::int64_t editing_id   = 0;     // 0 = create
    char sku[64]              = "";
    char barcode[64]          = "";
    char name[128]            = "";
    char cost[32]             = "0";
    char price[32]            = "0";
    char tax_bps[16]          = "0";
    char reorder[16]          = "0";
    char opening_stock[16]    = "0";
    char voltage[32]          = "";
    char wattage[32]          = "";
    char brand[64]            = "";
    int  category_index       = 0;     // index into categories_ (0 = none)
    int  supplier_index       = 0;     // index into suppliers_ (0 = none)
    int  unit_type_index      = 0;     // index into pos::core::kUnitTypes
    std::string error;
};

// Category editor form.
struct CategoryForm {
    bool         visible    = false;
    std::int64_t editing_id = 0;
    char name[64]           = "";
    char description[160]   = "";
    std::string error;
};

// Supplier editor form.
struct SupplierForm {
    bool         visible    = false;
    std::int64_t editing_id = 0;
    char name[64]           = "";
    char phone[32]          = "";
    char contact[64]        = "";
    char terms[8]           = "0";
    char notes[160]         = "";
    std::string error;
};

// Every surface of the app. The shell shows one at a time in the content
// region next to the left navigation rail (see App::draw_shell).
enum class PageId {
    Checkout,
    Inventory,
    SalesVoid,
    Categories,
    Suppliers,
    Payments,
    Expenses,
    DueReminders,
    Customers,
    Transfers,
    PurchaseOrders,
    SupplierBills,
    Reports,
    Dashboard,
    UserManagement,
    Settings,
    ActivityLog,
    BulkImport,
    MyAccount,
    About,
};

// App owns session state, repositories and actions; each page in
// src/ui/pages/ only renders state and forwards button presses to these
// actions. Pages are friends so that state stays private to App while the
// per-page file (rather than this one) holds the rendering code.
class App {
public:
    explicit App(pos::db::DatabaseManager& db);

    // Optional SDL text/Enter events, used for hardware keyboard-wedge
    // scanners when ImGui is not capturing text.
    void handle_event(const SDL_Event& e);

    // Draw one frame (login screen or the authenticated rail shell).
    void draw();

    // What the shared deactivate dialog is asking about. Category, supplier and
    // user toggles use it too, so one dialog serves every list.
    enum class DeactivateTarget { None, Product, Category, Supplier, User };

    // ---- Stage 19a test surface (stage25_confirmations_test only) -----------
    // These set state and call the same actions the pages call. They exist so the
    // confirm can be exercised headlessly; nothing in the app calls them.
    void test_sign_in(const std::string& user, const std::string& pin);
    void test_select_stock(std::int64_t product_id);
    void test_set_adjustment(const std::string& delta, int reason_index,
                             const std::string& reference);
    void test_pin_assign(const std::string& current_pin, const std::string& new_pin,
                         const std::string& confirm_pin);
    bool is_manager_for_test() const { return is_manager(); }
    bool pin_change_required_for_test() const { return pin_change_required(); }
    void change_own_pin_for_test() { change_own_pin(); }
    void request_adjustment_confirmation();
    void request_deactivate_for_test(DeactivateTarget target, std::int64_t id,
                                     const std::string& label) {
        request_deactivate(target, id, label);
    }
    void draw_confirmations_for_test() { draw_confirmations(); }
    void set_product_active_for_test(std::int64_t id, bool v) { set_product_active(id, v); }
    void set_category_active_for_test(std::int64_t id, bool v) { set_category_active(id, v); }
    void set_supplier_active_for_test(std::int64_t id, bool v) { set_supplier_active(id, v); }
    void set_user_active_for_test(std::int64_t id, bool v) { set_user_active(id, v); }
    // Stub the adjustment dialog only; clear restores the production draw().
    void set_adjust_answer_for_test(std::function<bool(ui::ConfirmDialog&)> f) {
        confirm_adjust_.answer = [this, f]() { return f(confirm_adjust_); };
    }
    void clear_adjust_answer_for_test() { confirm_adjust_.answer = nullptr; }
    void set_deactivate_answer_for_test(std::function<bool(ui::ConfirmDialog&)> f) {
        confirm_deactivate_.answer = [this, f]() { return f(confirm_deactivate_); };
    }
    // 19b-1 hotkey test surface: put the app on Checkout with a given cart and
    // tender, and dispatch a synthetic key.
    void test_go_to(PageId p) { go_to(p); }
    void test_set_cart(const std::vector<CartLine>& c) { cart_ = c; }
    void test_set_tender(int index, const std::string& tendered) {
        tender_index_ = index;
        std::snprintf(tendered_buf_, sizeof tendered_buf_, "%s", tendered.c_str());
    }
    void test_dispatch_hotkey(bool f1, bool f2) { dispatch_hotkey(f1, f2); }
    // Stage 21 post-sale / completed-sales test surface.
    void test_complete_sale() { complete_sale(); }
    bool post_sale_visible_for_test() const { return post_sale_.visible; }
    std::int64_t post_sale_sale_id_for_test() const { return post_sale_.sale_id; }
    const std::string& post_sale_receipt_no_for_test() const { return post_sale_.receipt_no; }
    std::int64_t post_sale_grand_total_for_test() const { return post_sale_.grand_total_cents; }
    std::int64_t post_sale_change_for_test() const { return post_sale_.change_cents; }
    std::size_t post_sale_line_count_for_test() const { return post_sale_.lines.size(); }
    void test_clear_post_sale() { clear_post_sale(); }
    // Stage 24 probe surface: open/close a small modal headlessly to measure its
    // rect. Nothing in the app calls these.
    void test_open_modal_for_probe(const std::string& which, bool open) {
        if (which == "customer") {
            if (open) { clear_customer_form(); customer_form_visible_ = true; }
            else customer_form_visible_ = false;
        } else if (which == "product") {
            if (open) { product_form_ = ProductForm{}; product_form_.visible = true; }
            else product_form_.visible = false;
        } else if (which == "category") {
            if (open) { category_form_ = CategoryForm{}; category_form_.visible = true; }
            else category_form_.visible = false;
        } else if (which == "supplier") {
            if (open) { supplier_form_ = SupplierForm{}; supplier_form_.visible = true; }
            else supplier_form_.visible = false;
        } else if (which == "payment") {
            pay_form_visible_ = open;
        } else if (which == "expense") {
            expense_form_visible_ = open;
        } else if (which == "reminder") {
            reminder_form_visible_ = open;
            if (!open) reminder_editing_id_ = 0;
        }
    }
    // Bottom-right corner of key action buttons, recorded while drawing (probe
    // checks they are inside the viewport). Zero when the page is not shown.
    void test_click_targets_for_probe(ImVec2* complete_sale, ImVec2* export_btn) const {
        if (complete_sale) *complete_sale = last_complete_sale_rect_max_;
        if (export_btn) *export_btn = last_export_rect_max_;
    }
    bool test_can_complete_sale() const { return can_complete_sale(); }
    // Stage 26.2 type-ahead probe hooks: drive the manual search buffer and the
    // type-ahead filter headlessly (the filter itself is public).
    void test_set_search(const char* s) {
        std::snprintf(search_buf_, sizeof search_buf_, "%s", s);
    }
    std::vector<pos::db::ProductStock> test_typeahead(const std::string& query) const {
        return checkout_typeahead(query);
    }
    void test_add_to_cart(const pos::core::Product& p) { add_to_cart(p); }
    std::size_t test_cart_size() const { return cart_.size(); }
    std::int64_t test_print_count() const { return print_attempts_; }
    const std::string& test_print_message() const { return print_message_; }
    void open_adjust_confirm_for_test() { confirm_adjust_.open("t", "d", "yes"); }
    void cancel_adjust_confirm_for_test() { confirm_adjust_.cancel(); }
    bool adjust_confirm_open_for_test() const { return confirm_adjust_.is_open(); }
    bool deactivate_confirm_open_for_test() const { return confirm_deactivate_.is_open(); }

private:
    struct Totals {
        std::int64_t subtotal = 0;
        std::int64_t discount = 0;
        std::int64_t tax      = 0;
        std::int64_t grand    = 0;
    };

    // Repositories / services
    pos::db::DatabaseManager&   db_;
    pos::db::UserRepository     users_;
    pos::db::ProductRepository  products_;
    pos::db::CategoryRepository categories_repo_;
    pos::db::SupplierRepository suppliers_repo_;
    pos::db::SalesRepository    sales_;
    pos::db::ReportsRepository  reports_;
    pos::db::PaymentRepository     payments_repo_;
    pos::db::ExpenseRepository     expenses_repo_;
    pos::db::DueReminderRepository reminders_repo_;
    pos::db::SettingsRepository    settings_repo_;
    pos::db::AuditLogRepository    audit_repo_;
    pos::db::ReversalRepository    reversals_repo_;
    pos::db::CustomerRepository    customers_repo_;
    pos::db::TransferRepository    transfers_repo_;
    pos::db::PurchaseOrderRepository purchase_orders_repo_;
    pos::db::SupplierBillRepository  supplier_bills_repo_;
    pos::hardware::BarcodeScanner scanner_;

    // Active surface and the rail's group expansion state.
    PageId page_ = PageId::Checkout;
    // Stage 21: top-header search box (wired to the active page's existing
    // search action; never auto-focused so the scanner field keeps focus).
    char   header_search_buf_[128] = "";
    bool   rail_goods_open_     = true;
    bool   rail_catalog_open_   = true;
    bool   rail_money_open_     = true;
    bool   rail_stock_open_     = true;
    bool   rail_insights_open_  = true;
    bool   rail_admin_open_     = true;
    bool   rail_account_open_   = true;

    // Session
    std::optional<pos::db::User> current_user_;
    std::string                  login_error_;

    // Login form
    char login_user_[64] = "admin";
    char login_pin_[32]  = "";

    // Checkout
    char search_buf_[128]  = "";
    char barcode_buf_[128] = "";
    std::vector<CartLine>              cart_;
    std::vector<pos::core::Product>    search_results_;
    char discount_buf_[32] = "0";
    char tendered_buf_[32] = "";
    int  tender_index_     = 0;
    std::string checkout_message_;
    bool        checkout_error_ = false;
    std::string receipt_text_;
    std::string receipt_escpos_;        // kept so "Print" can resend without re-recording
    // Stage 20 Phase 3a: the PDF bytes for the same receipt (opt-in output).
    std::string receipt_pdf_;
    std::string receipt_file_stem_;     // filesystem-safe name for the file fallback
    std::string print_message_;
    bool        print_error_ = false;
    // Stage 21 (1x-theme-5): post-sale panel state. Populated from the SaleOutput
    // and the cart at completion; persists until "New sale". Everything is
    // display data copied from the sale that just committed (no recomputation).
    struct PostSalePanel {
        bool        visible = false;
        std::int64_t sale_id = 0;
        std::string receipt_no;
        std::string created_at;
        std::string cashier;
        std::string tender_type;
        std::int64_t subtotal_cents = 0;
        std::int64_t discount_cents = 0;
        std::int64_t tax_cents = 0;
        std::int64_t grand_total_cents = 0;
        std::int64_t tendered_cents = 0;
        std::int64_t change_cents = 0;
        struct Line {
            std::string sku, name, unit;
            std::int64_t quantity = 0;
            std::int64_t unit_price_cents = 0;
            std::int64_t line_total_cents = 0;
        };
        std::vector<Line> lines;
        // Second receipt view toggle ("View receipt").
        bool show_receipt_text = false;
    };
    PostSalePanel post_sale_;
    // 19b-1: count of print attempts, for the hotkey test (no behaviour change).
    std::int64_t print_attempts_ = 0;
    // Receipt of the sale selected on Sales / Void (loaded for a reprint).
    std::string sales_receipt_text_;
    std::string sales_receipt_escpos_;
    std::string sales_receipt_for_;     // receipt_no the cached text belongs to

    // Electrical catalog (shared by Inventory + Checkout)
    std::vector<pos::db::Category>                 categories_;
    std::vector<pos::db::Supplier>                 suppliers_;
    bool                                           lookup_dirty_ = true;
    int                                            category_filter_ = 0;   // 0 = all
    int                                            supplier_filter_ = 0;   // 0 = all
    bool                                           show_inactive_ = false;   // Inventory
    bool                                           cat_show_inactive_ = true;    // Categories
    bool                                           sup_show_inactive_ = true;    // Suppliers
    ProductForm                                    product_form_;
    CategoryForm                                   category_form_;
    SupplierForm                                   supplier_form_;
    std::string                                    catalog_message_;
    bool                                           catalog_error_ = true;

    // Inventory
    std::vector<pos::db::ProductStock> stock_rows_;
    bool        stock_dirty_     = true;
    int         inventory_selected_ = -1;
    char        adjust_delta_[32]    = "0";
    int         adjust_reason_index_ = 0;
    char        adjust_reference_[64] = "";
    std::string inventory_message_;
    bool        inventory_error_ = false;

    // Dashboard
    char        dash_date_[16] = "";
    bool        dash_dirty_    = true;
    pos::db::DailySummary                dash_summary_;
    pos::db::DayReceipts                 dash_receipts_;   // net receipts (voided net out)
    pos::db::CreditSalesSummary          dash_credit_;     // on-account figure (Stage 16)
    std::vector<pos::db::TenderTotal>    dash_tenders_;
    std::vector<pos::db::LowStockItem>   dash_low_stock_;
    std::vector<pos::db::TopItem>        dash_top_items_;
    std::string                          dash_message_;
    bool                                 dash_error_ = false;
    ImVec2                               last_complete_sale_rect_max_ {0, 0};
    ImVec2                               last_export_rect_max_ {0, 0};
    // Stage 21 (1x-theme-4): read-only analytics window, computed once per
    // refresh from the existing single-day queries (no new repository calls).
    bool                                 dash_has_prior_   = false;
    bool                                 dash_has_yest_    = false;
    pos::db::DailySummary                dash_prior_;       // previous day in the window
    pos::db::DailySummary                dash_yesterday_;   // day before dash_date_
    std::vector<pos::db::DailySummary>   dash_window_;      // per-day, oldest -> newest
    std::string                          dash_window_from_;
    std::string                          dash_window_last_;  // latest day that had sales
    pos::db::DailySummary                dash_window_last_sum_;
    pos::db::DayReceipts                 dash_window_receipts_;  // net over the window
    std::vector<pos::db::SaleSummaryRow> dash_recent_sales_;   // includes VOIDED
    std::vector<pos::db::TenderTotal>    dash_window_tenders_;  // window totals by tender

    // As-of stamp for the "data as of" footer, updated by note_refresh().
    std::string refreshed_stamp_;   // "HH:MM:SSZ" UTC
    // True for exactly the frame in which a repository data query ran.
    bool refreshing_ = false;

    // Sales / void
    char        sales_date_[16] = "";
    std::vector<pos::db::SaleSummaryRow> sale_rows_;
    std::vector<pos::db::SaleLineRow>    selected_sale_lines_;
    bool        sales_dirty_     = true;
    int         sale_selected_   = -1;
    std::int64_t lines_for_sale_ = -1;
    char        void_reason_[128] = "";
    std::string sales_message_;
    bool        sales_error_ = false;

    // ---- Payments (Stage 9) ----
    bool        payments_dirty_ = true;
    std::vector<pos::db::Payment> payment_rows_;
    char        pay_date_[16] = "";
    // 19c-3: optional range and method filter for the Payments list. When
    // pay_range_on_ is false the page is the single day, unchanged.
    bool        pay_range_on_ = false;
    char        pay_from_[16] = "";
    char        pay_to_[16] = "";
    int         pay_method_filter_ = 0;   // 0 = all, else index into kPaymentMethods
    // Record-payment form: 0 = inbound customer, 1 = outbound supplier.
    bool        pay_form_visible_ = false;
    int         pay_direction_index_ = 0;
    int         pay_method_index_ = 0;       // index into kPaymentMethods
    int         pay_supplier_index_ = 0;     // 0 = unlinked, then suppliers_
    int         pay_reminder_index_ = 0;     // 0 = none, then open reminders
    char        pay_amount_buf_[32] = "";
    char        pay_external_ref_[64] = "";
    std::vector<pos::db::DueReminder> pay_open_reminders_;
    std::string payments_message_;
    bool        payments_error_ = false;
    // Stage 14: totals of the listed payments, per method (index = kPaymentMethods).
    std::int64_t pay_method_totals_[4] = {0, 0, 0, 0};
    std::int64_t pay_inbound_cents_  = 0;
    std::int64_t pay_outbound_cents_ = 0;
    // Reminder picked on the Due Reminders page ("Record payment" preselects it).
    std::int64_t pay_prefill_reminder_id_ = 0;
    // Stage 15: reversal state. `pay_reversed_` maps payment id -> reversed cents,
    // `pay_reversals_` holds every reversal row of the listed day.
    std::vector<pos::db::Reversal> pay_reversals_;
    std::int64_t pay_reversal_total_ = 0;
    std::int64_t pay_reversal_selected_id_ = 0;   // payment id chosen for reversal
    char         pay_reason_[160] = "";
    // Stage 18c: result of the last "Test printer" press.
    std::string  printer_test_message_;
    bool         printer_test_error_ = false;
    std::string  pay_reversal_message_;
    bool         pay_reversal_error_ = false;
    // Expense date-range preset: 0 = custom, 1 = today, 2 = this month.
    int          exp_range_index_ = 0;

    // ---- Expenses (Stage 9) ----
    bool        expenses_dirty_ = true;
    std::vector<pos::db::Expense> expense_rows_;
    std::vector<pos::db::ExpenseTotal> expense_totals_;
    std::int64_t                      expense_grand_cents_ = 0;
    char        exp_from_[16] = "";
    char        exp_to_[16]   = "";
    bool        expense_form_visible_ = false;
    // 19b-2: expense reversal (a typo correction is a reversal + a new expense).
    std::int64_t expense_reverse_selected_id_ = 0;
    char         expense_reverse_amount_[32] = "";
    char         expense_reverse_reason_[160] = "";
    std::vector<pos::db::ExpenseReversal> expense_reversals_;
    char        exp_category_[64] = "";
    char        exp_title_[128]   = "";
    char        exp_amount_buf_[32] = "";
    char        exp_payee_[64] = "";
    char        exp_notes_[160] = "";
    char        exp_date_[16]  = "";
    int         exp_method_index_ = 0;
    std::string expenses_message_;
    bool        expenses_error_ = false;

    // ---- Due reminders (Stage 9) ----
    bool        reminders_dirty_ = true;
    std::vector<pos::db::DueReminder> reminder_rows_;
    bool        reminders_show_paid_ = false;
    bool        reminder_form_visible_ = false;
    std::int64_t reminder_editing_id_ = 0;   // 0 = create
    int         reminder_party_index_ = 0;   // 0 = customer, 1 = supplier
    char        reminder_party_name_[96] = "";
    int         reminder_supplier_index_ = 0;
    char        reminder_reference_[64] = "";
    char        reminder_total_buf_[32] = "";
    char        reminder_due_date_[16] = "";
    char        reminder_notes_[160] = "";
    int         reminder_selected_ = -1;
    std::int64_t reminder_selected_id_ = 0;   // id of the selected row
    std::string reminders_message_;
    bool        reminders_error_ = false;

    // ---- Confirmations (Stage 14) ----
    // One dialog per destructive action so two cannot fight over one popup id.
    ui::ConfirmDialog confirm_void_;
    ui::ConfirmDialog confirm_deactivate_;
    // 19a: Apply adjustment's confirm. confirm_adjust_product_id_ is captured
    // when the dialog opens so the write cannot be retargeted behind the modal.
    ui::ConfirmDialog confirm_adjust_;
    std::int64_t      confirm_adjust_product_id_ = 0;
    ui::ConfirmDialog confirm_mark_overdue_;
    ui::ConfirmDialog confirm_reverse_;     // Stage 15: payment reversal
    ui::ConfirmDialog confirm_reverse_customer_;   // Stage 16: customer payment

    DeactivateTarget deactivate_target_ = DeactivateTarget::None;
    std::int64_t     deactivate_target_id_ = 0;

    // ---- Users (Stage 10) ----
    bool         users_dirty_ = true;
    std::vector<pos::db::User> user_rows_;
    std::int64_t selected_user_id_ = 0;
    char         user_name_buf_[40] = "";   // edit form, filled on selection
    int          user_role_index_ = 0;      // index into kRoles for the edit form
    char         new_user_name_[40] = "";
    char         new_user_pin_[40]  = "";
    int          new_user_role_index_ = 0;
    std::string  users_message_;
    bool         users_error_ = false;

    // ---- Settings (Stage 10) ----
    bool                              settings_dirty_ = true;
    std::vector<pos::db::Setting>     settings_rows_;      // all()
    // Working copies of each value, indexed like settings_rows_. (A raw array
    // of arrays: std::vector cannot hold C arrays portably.) Sized from
    // settings_rows_ by refresh_settings().
    std::unique_ptr<char[][256]>      settings_bufs_;
    std::size_t                       settings_buf_count_ = 0;
    std::string                       settings_message_;
    bool                              settings_error_ = false;

    // ---- Activity log (Stage 10) ----
    bool                                   audit_dirty_ = true;
    std::vector<pos::db::AuditRow>         audit_rows_;
    char                                   audit_from_[16] = "";
    char                                   audit_to_[16] = "";
    std::vector<std::string>               audit_users_;
    std::vector<std::string>               audit_actions_;
    int                                    audit_user_index_ = 0;   // 0 = any
    int                                    audit_action_index_ = 0; // 0 = any
    std::string                            audit_message_;
    bool                                   audit_error_ = false;

    // ---- My Account (Stage 10) ----
    char        account_current_pin_[40] = "";
    char        account_new_pin_[40] = "";
    char        account_confirm_pin_[40] = "";
    std::string account_message_;
    bool        account_error_ = false;

    // ---- Customers (Stage 16) ----
    bool                                    customers_dirty_ = true;
    std::vector<pos::db::Customer>          customer_rows_;
    std::vector<pos::db::CustomerLedgerRow> customer_ledger_;
    std::int64_t                            customer_selected_id_ = 0;
    std::int64_t                            customer_form_id_ = 0;   // 0 = create
    bool                                    customer_form_visible_ = false;   // Stage 23-1a small modal
    std::int64_t                            customer_balance_cents_ = 0;
    char                                    cust_name_[96]  = "";
    char                                    cust_phone_[32] = "";
    char                                    cust_notes_[160] = "";
    char                                    cust_limit_buf_[32] = "";
    char                                    cust_pay_amount_[32] = "";
    char                                    cust_pay_ref_[64] = "";
    int                                     cust_pay_method_index_ = 0;
    std::int64_t                            cust_reverse_ledger_id_ = 0;   // PAYMENT row chosen to reverse
    char                                    cust_reverse_amount_[32] = "";
    char                                    cust_reverse_reason_[160] = "";
    std::string                             customers_message_;
    bool                                    customers_error_ = false;
    // Checkout: "Charge to account" needs a customer (0 = none, then customers_).
    int                                     charge_customer_index_ = 0;

    // ---- Transfers (Stage 17a-4) ----
    bool                              transfers_dirty_ = true;
    std::vector<pos::db::Location>    transfer_locations_;
    std::vector<pos::db::StockTransfer> transfer_rows_;
    int                               transfer_from_index_ = 0;
    int                               transfer_to_index_ = 0;
    int                               transfer_product_index_ = 0;   // 0 = none, then stock_rows_
    char                              transfer_qty_[16] = "1";
    char                              transfer_reference_[64] = "";
    std::string                       transfers_message_;
    bool                              transfers_error_ = false;

    // ---- Purchase orders (Stage 17b) ----
    bool                                   po_dirty_ = true;
    std::vector<pos::db::PurchaseOrder>    po_rows_;
    std::int64_t                           po_selected_id_ = 0;
    // Draft form: supplier + one line (product, qty, cost) kept simple this arc.
    int                                    po_supplier_index_ = 0;   // 0 = none, then suppliers_
    int                                    po_product_index_ = 0;    // 0 = none, then stock_rows_
    char                                   po_qty_[16] = "1";
    char                                   po_cost_[16] = "0";
    char                                   po_reference_[64] = "";
    std::string                            po_message_;
    bool                                   po_error_ = false;
    ui::ConfirmDialog                      confirm_receive_po_;
    ui::ConfirmDialog                      confirm_cancel_po_;

    // ---- Supplier bills (Stage 17c) ----
    bool                                      bills_dirty_ = true;
    std::vector<pos::db::SupplierBill>        bill_rows_;
    std::vector<pos::db::Reversal>            bill_reversals_;   // SUPPLIER_BILL_PAYMENT
    std::int64_t                              bill_selected_id_ = 0;
    int                                       bill_supplier_index_ = 0;   // 0 = none, then suppliers_
    char                                      bill_total_[16] = "";
    char                                      bill_date_[16] = "";
    char                                      bill_due_date_[16] = "";
    char                                      bill_reference_[64] = "";
    char                                      bill_pay_amount_[16] = "";
    char                                      bill_pay_ref_[64] = "";
    int                                       bill_pay_method_index_ = 0;
    std::int64_t                              bill_reverse_payment_id_ = 0;
    char                                      bill_reverse_amount_[16] = "";
    char                                      bill_reverse_reason_[160] = "";
    std::string                               bills_message_;
    bool                                      bills_error_ = false;
    ui::ConfirmDialog                         confirm_reverse_bill_;

    // ---- Reports (Stage 12) ----
    bool                     reports_dirty_ = true;
    char                     rep_date_[16] = "";
    // 19c-1: an optional inclusive range. When rep_range_on_ is false the page
    // is the single day (rep_date_), unchanged for Dashboard/CSV callers.
    bool                     rep_range_on_ = false;
    char                     rep_from_[16] = "";
    char                     rep_to_[16] = "";
    std::vector<pos::db::ReportsRepository::CashierTotals> rep_cashiers_;
    pos::db::DailySummary    rep_summary_;
    pos::db::DayReceipts     rep_receipts_;
    std::vector<pos::db::TenderTotal> rep_tenders_;
    pos::db::ProfitSummary   rep_profit_;
    pos::db::StockValuation  rep_valuation_;
    std::int64_t             rep_expenses_cents_ = 0;
    std::int64_t             rep_net_after_expenses_ = 0;
    char                     rep_csv_path_[260] = "";
    std::string              reports_message_;
    bool                     reports_error_ = false;

    // ---- Bulk import (Stage 11) ----
    char                     import_path_[260] = "";
    int                      import_kind_ = 0;          // 0 products, 1 categories, 2 suppliers
    std::vector<std::string> import_header_;
    std::vector<std::vector<std::string>> import_cells_;   // one row per CSV record
    std::vector<std::string> import_errors_;               // aligned with import_cells_
    std::string              import_message_;
    bool                     import_error_ = false;

    // ---- About (Stage 10) ----
    std::string about_info_;
    std::string about_integrity_;
    bool        about_dirty_ = true;
    bool        about_error_ = false;

    // Shell (drawn in App.cpp)
    void draw_login();
    void draw_shell();
    void draw_nav_rail();           // slim icon rail, inside the shell window
    void draw_header_bar();         // top header bar (title/search/session)
    void clear_post_sale();         // "New sale": hide the post-sale panel
    const char* page_title(PageId page) const;
    void draw_page(PageId page);    // dispatcher for the content region
    void go_to(PageId page);        // switch page + mark its data stale

    // Actions / helpers (implemented in App.cpp)
    void attempt_login();
    void sign_out();
    void invalidate_catalog();
    void refresh_catalog_lookups();
    void submit_code(const std::string& raw);
    void add_to_cart(const pos::core::Product& p);
    // Stage 26.2: per-keystroke type-ahead over the in-memory stock cache
    // (the same stock_rows_ the quick-pick tiles use) — zero repository calls.
    // Returns the matching rows, capped, for a display-only filter shown under
    // the manual search box. The barcode field / scanner terminator are
    // untouched; this only reads the cache.
    std::vector<pos::db::ProductStock> checkout_typeahead(const std::string& query) const;
    void complete_sale();
    // Stage 26.2: turns the known record_sale / customer_repository refusal
    // strings into cashier-readable sentences. The raw string is kept for the
    // console log only; it never reaches the UI verbatim.
    std::string friendly_refusal(const std::string& raw,
                                 std::int64_t tendered_minor,
                                 const Totals& totals);
    void refresh_stock();
    bool apply_adjustment();   // true when the write landed, false otherwise
    void refresh_dashboard();
    void refresh_sales();
    void load_selected_sale_lines();
    void void_selected_sale();

    // Stage 14
    void request_deactivate(DeactivateTarget target, std::int64_t id,
                            const std::string& label);
    void draw_confirmations();                            // drawn by the shell
    void print_receipt_for_sale(std::int64_t sale_id);   // reprint, voided included
    void open_record_payment_for_reminder(std::int64_t reminder_id);
    void set_expense_range_today();
    void set_expense_range_month();
    // Stage 18a: the receipt/About identity read from ShopSettings.
    void apply_shop_settings(pos::hardware::Receipt& r);
    // Prints to the configured printer; on an unset/failing printer the bytes go
    // to receipt_path/<file_stem>.escpos. `file_stem` must be filesystem-safe.
    void print_to_configured_printer(const std::string& bytes, const std::string& file_stem);
    // Stage 18b: label for the selected Inventory product (name, price, barcode).
    void print_product_label(std::int64_t product_id);
    // Stage 18c: send a known test page through the real print path.
    void run_printer_test();
    // 19b-1: Checkout hotkeys (F1 complete, F2 print). Gate helpers.
    void handle_checkout_hotkeys();
    // The single dispatch point for the hotkeys (test calls it directly).
    void dispatch_hotkey(bool f1, bool f2);
    bool can_complete_sale() const;
    bool any_dialog_open() const;

    // Stage 17c: supplier bills
    void refresh_supplier_bills();
    void select_supplier_bill(std::int64_t bill_id);
    void create_supplier_bill();
    void pay_supplier_bill();
    void reverse_supplier_bill_payment();
    // Stage 17b: purchase orders
    void refresh_purchase_orders();
    void create_purchase_order();
    void send_purchase_order();
    void receive_purchase_order();   // writes PO_RECEIVE at main_location_id()
    void cancel_purchase_order();
    void select_purchase_order(std::int64_t po_id);
    // Stage 17a: transfers
    void refresh_transfers();
    void submit_transfer();
    // Stage 16: customers
    void refresh_customers();
    void select_customer(std::int64_t customer_id);
    void clear_customer_form();
    void open_edit_customer(std::int64_t customer_id);
    void save_customer();
    void record_customer_payment();
    void reverse_customer_payment();
    void reverse_selected_payment();                // Stage 15
    std::int64_t payment_reversed_cents(std::int64_t payment_id) const;
    void save_import_sample(const std::string& path);

    // Electrical catalog actions (src/ui/App.cpp)
    void open_create_product();
    void open_edit_product(std::int64_t product_id);
    void save_product();
    void open_create_category();
    void open_edit_category(std::int64_t category_id);
    void save_category();
    void set_category_active(std::int64_t category_id, bool active);
    void set_product_active(std::int64_t product_id, bool active);
    void save_supplier();
    void set_supplier_active(std::int64_t supplier_id, bool active);
    void open_create_supplier();
    void open_edit_supplier(std::int64_t supplier_id);

    // Money actions (Stage 9)
    void refresh_payments();
    void open_record_payment();
    void record_payment();
    void refresh_expenses();
    void open_record_expense();
    void record_expense();
    // 19b-2: reverse (never delete) an expense; reason required.
    void reverse_selected_expense();
    std::int64_t expense_reversed_cents(std::int64_t expense_id);
    void refresh_reminders();
    void open_create_reminder();
    void open_edit_reminder(std::int64_t reminder_id);
    void save_reminder();
    void mark_reminders_overdue();

    // Admin / account actions (Stage 10)
    void refresh_users();
    void select_user(std::int64_t user_id);
    void create_user();
    void save_user();
    void set_user_active(std::int64_t user_id, bool active);
    void reset_user_pin();
    void refresh_settings();
    void save_setting(std::size_t index);
    void refresh_activity_log();
    void refresh_about();
    void change_own_pin();

    // Reports (Stage 12)
    void refresh_reports();
    void export_reports_csv();

    // Printing (Stage 13)
    void print_last_receipt();

    // Bulk import (Stage 11)
    void preview_import();
    void commit_import();

    // The location this till sells from and receives POs at. One till per
    // terminal this arc, so this is 'Main' (resolved by LocationRepository).
    // Sale and PO-receive call this; no page outside Transfers offers a
    // location selector (see stage-17a.md).
    std::int64_t main_location_id();

    bool is_manager() const;
    // B4: true while the signed-in user must choose a new PIN (seeded default).
    bool pin_change_required() const;
    static Totals compute_totals(const std::vector<CartLine>& cart,
                                 std::int64_t discount_total,
                                 std::vector<std::int64_t>* line_totals = nullptr);
    // Stage 20: today/yesterday in the configured business timezone.
    std::string today_iso();   // Stage 20: the configured business day
    std::string business_date_offset(int days);
    static std::string now_iso();
    static std::string trim(const std::string& s);
    static std::int64_t parse_i64(const char* s);

    // ---- refresh state (synchronous local DB) ----
    // Set by note_refresh() while a repository data query runs; cleared at the
    // end of the frame (App::draw). is_refreshing() is the honest "a query
    // ran this frame" signal the pages use for their "Refreshing…" marker and
    // refreshed_stamp_ holds the "data as of" time.
    void note_refresh();
    bool is_refreshing() const;
    void refresh_done();
    // Footer "data as of" stamp, or "" until the first refresh.
    const char* data_as_of() const { return refreshed_stamp_.c_str(); }

    // Page renderers, one per file in src/ui/pages/.
    friend void draw_checkout_page(App& app);
    friend void draw_inventory_page(App& app);
    friend void draw_dashboard_page(App& app);
    friend void draw_sales_page(App& app);
    friend void draw_login_page(App& app);
    friend void draw_categories_page(App& app);
    friend void draw_suppliers_page(App& app);
    friend void draw_payments_page(App& app);
    friend void draw_expenses_page(App& app);
    friend void draw_due_reminders_page(App& app);
    friend void draw_customers_page(App& app);
    friend void draw_transfers_page(App& app);
    friend void draw_purchase_orders_page(App& app);
    friend void draw_supplier_bills_page(App& app);
    friend void draw_reports_page(App& app);
    friend void draw_users_page(App& app);
    friend void draw_settings_page(App& app);
    friend void draw_activity_log_page(App& app);
    friend void draw_bulk_import_page(App& app);
    friend void draw_my_account_page(App& app);
    friend void draw_about_page(App& app);
    friend void draw_product_form(App& app);     // modal
    friend void draw_category_form(App& app);    // modal
    friend void draw_supplier_form(App& app);    // modal
    friend void draw_payment_form(App& app);     // modal
    friend void draw_expense_form(App& app);     // modal
    friend void draw_reminder_form(App& app);    // modal
};

} // namespace pos::ui
