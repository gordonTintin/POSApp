#pragma once

// Per-page renderers. Each lives in its own translation unit under
// src/ui/pages/ and is a friend of App, so it can read/write App state while
// that state stays private to App. A page only renders state and forwards
// button presses to App actions; it never mutates the ledger itself.

namespace pos::ui {

class App;

// Goods
void draw_login_page(App& app);          // pre-session
void draw_checkout_page(App& app);
void draw_inventory_page(App& app);
void draw_sales_page(App& app);

// Catalog
void draw_categories_page(App& app);
void draw_suppliers_page(App& app);

// Money
void draw_payments_page(App& app);
void draw_expenses_page(App& app);
void draw_due_reminders_page(App& app);
void draw_customers_page(App& app);
void draw_transfers_page(App& app);
void draw_purchase_orders_page(App& app);
void draw_supplier_bills_page(App& app);

// Insights
void draw_reports_page(App& app);
void draw_dashboard_page(App& app);

// Admin
void draw_users_page(App& app);
void draw_settings_page(App& app);
void draw_activity_log_page(App& app);
void draw_bulk_import_page(App& app);

// Account
void draw_my_account_page(App& app);
void draw_about_page(App& app);

// Modals shown over the shell
void draw_product_form(App& app);
void draw_category_form(App& app);
void draw_supplier_form(App& app);
void draw_payment_form(App& app);
void draw_expense_form(App& app);
void draw_reminder_form(App& app);

} // namespace pos::ui
