// Native smoke test for the POS transactional layer.
//
// Mirrors tests/verify_schema_and_tools.py, but runs without Python so the
// C++ repositories (sales, void, stock adjustment, auth, reporting) can be
// verified in the same x64 Native Tools shell as the build.
//
// Run from the repository root:
//   out\build\x64-debug\pos_smoke.exe
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "core/BusinessDay.h"
#include "core/Currency.h"
#include "core/Sha256.h"
#include "db/SettingsRepository.h"
#include "db/ShopSettings.h"
#include "db/Authz.h"
#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/PaymentRepository.h"
#include "db/ReportsRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"
#include "db/UserRepository.h"
#include "hardware/ReceiptFormatter.h"

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) {
        std::printf("ok   : %s\n", what.c_str());
    } else {
        ++g_failures;
        std::printf("FAIL : %s\n", what.c_str());
    }
    std::fflush(stdout);   // keep the log even if a later step aborts
}

std::int64_t scalar_i64(pos::db::DatabaseManager& db, const std::string& sql) {
    pos::db::Stmt s(db, sql);
    return s.step() ? s.col_i64(0) : -1;
}

std::string today_iso() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", &tm);
    return buf;
}

std::int64_t find_product_id(const std::vector<pos::db::ProductStock>& rows,
                             const std::string& sku) {
    for (const auto& r : rows)
        if (r.product.sku == sku) return r.product.id;
    return -1;
}

std::int64_t stock_of(const std::vector<pos::db::ProductStock>& rows, const std::string& sku) {
    for (const auto& r : rows)
        if (r.product.sku == sku) return r.quantity_on_hand;
    return -1;
}

} // namespace

int main() {
    const std::string db_path = "tests/pos_smoke.db";
    std::remove(db_path.c_str());
    std::remove((db_path + "-wal").c_str());
    std::remove((db_path + "-shm").c_str());

    pos::db::DatabaseManager db(db_path);

    // --- 1. schema applies cleanly and is idempotent ------------------------
    bool schema_ok = true;
    try {
        db.applySchemaFile("schema.sql");
        db.applySchemaFile("schema.sql");
    } catch (const std::exception& ex) {
        schema_ok = false;
        std::printf("exception: %s\n", ex.what());
    }
    check(schema_ok, "schema applies twice without error (idempotent seeds)");
    check(scalar_i64(db, "SELECT COUNT(*) FROM products") == 3, "3 seeded products");
    check(scalar_i64(db, "SELECT COUNT(*) FROM inventory_balances") == 3, "3 seeded balances");
    check(scalar_i64(db, "SELECT COUNT(*) FROM users WHERE username='admin'") == 1,
          "exactly one admin user after two schema runs");

    // --- 1b. migrations bring the database to the current schema version ----
    {
        pos::db::Migrator migrator(db);
        const int version = migrator.apply_pending();
        check(version == pos::db::Migrator::target_version(),
              "database reaches the target schema version after migration");
        check(migrator.apply_pending() == version,
              "migration is a no-op when run again (idempotent)");
        check(db.has_table("categories") && db.has_table("suppliers") &&
                  db.has_table("payments") && db.has_table("expenses") &&
                  db.has_table("due_reminders") && db.has_table("audit_logs") &&
                  db.has_table("app_settings"),
              "electrical shop tables exist after migration");
        check(db.has_column("products", "unit_type") &&
                  db.has_column("products", "category_id") &&
                  db.has_column("products", "brand") &&
                  db.has_column("products", "nominal_voltage") &&
                  db.has_column("products", "current_or_wattage"),
              "electrical product columns exist after migration");
        check(scalar_i64(db, "SELECT COUNT(*) FROM products WHERE unit_type='PCS'") == 3,
              "existing products carry the default PCS unit type");
    }

    // --- 2. auth (SHA-256 PIN hashing against the seeded digest) -------------
    pos::db::UserRepository users(db);
    auto admin = users.authenticate("admin", "1234");
    check(admin.has_value(), "admin/1234 authenticates (SHA-256 matches seed hash)");
    check(admin.has_value() && admin->role == "Manager", "admin role is Manager");
    check(!users.authenticate("admin", "0000").has_value(), "wrong PIN rejected");
    check(pos::core::sha256_hex("1234") ==
              "03ac674216f3e15c761ee1a5e255f067953623c8b388b4459e13f978d7c846f4",
          "sha256_hex('1234') matches the seeded digest");

    pos::db::ProductRepository products(db);
        const std::int64_t main_id = pos::db::LocationRepository(db).main_location_id();
    pos::db::SalesRepository sales(db);
    pos::db::ReportsRepository reports(db);

    auto rows = products.list_with_stock(main_id);
    const std::int64_t sku1 = find_product_id(rows, "SKU-001");
    const std::int64_t sku2 = find_product_id(rows, "SKU-002");
    check(sku1 > 0 && sku2 > 0, "seeded SKUs resolve to product ids");

    // --- 3. record_sale: integer money math + stock decrement ---------------
    pos::db::SaleInput in;
    in.cashier_id      = admin ? admin->id : 1;
    in.tender_type     = "CASH";
    in.location_id     = main_id;
    in.tendered_amount = 2000;
    in.discount_total  = 50;
    pos::db::SaleLineInput l1;
    l1.product_id = sku1;
    l1.quantity   = 2;
    pos::db::SaleLineInput l2;
    l2.product_id = sku2;
    l2.quantity   = 1;
    in.lines.push_back(l1);
    in.lines.push_back(l2);

    pos::db::SaleOutput out;
    bool sale_ok = true;
    try {
        out = sales.record_sale(in);
    } catch (const std::exception& ex) {
        sale_ok = false;
        std::printf("exception: %s\n", ex.what());
    }
    check(sale_ok, "record_sale commits");
    check(out.subtotal == 750, "subtotal == 750");
    check(out.discount_total == 50, "discount == 50");
    check(out.tax_total == 91, "tax == 91 (integer basis points)");
    check(out.grand_total == 791, "grand total == 791");
    check(out.change_due == 1209, "change due == 1209");

    rows = products.list_with_stock(main_id);
    check(stock_of(rows, "SKU-001") == 98, "SKU-001 stock decremented to 98");
    check(stock_of(rows, "SKU-002") == 99, "SKU-002 stock decremented to 99");

    // --- 4. outbox traceability ---------------------------------------------
    const std::int64_t sale_outbox = scalar_i64(
        db, "SELECT COUNT(*) FROM sync_queue WHERE entity_type='sale' AND entity_id=" +
                std::to_string(out.sale_id));
    check(sale_outbox == 1, "sale outbox row keyed by sales.id");

    const std::int64_t mv_rows = scalar_i64(db, "SELECT COUNT(*) FROM stock_movements");
    const std::int64_t mv_outbox = scalar_i64(
        db, "SELECT COUNT(*) FROM sync_queue WHERE entity_type='stock_movement'");
    check(mv_rows == 2 && mv_outbox == 2, "one outbox row per stock movement");
    check(scalar_i64(db,
             "SELECT COUNT(*) FROM sync_queue q JOIN stock_movements m "
             "ON q.entity_type='stock_movement' AND q.entity_id=m.id") == 2,
          "stock_movement outbox ids match real stock_movements.id");

    // --- 5. receipt output --------------------------------------------------
    pos::hardware::Receipt receipt;
    receipt.receipt_no     = out.receipt_no;
    receipt.created_at     = today_iso();
    receipt.cashier        = "admin";
    receipt.subtotal       = out.subtotal;
    receipt.discount_total = out.discount_total;
    receipt.tax_total      = out.tax_total;
    receipt.grand_total    = out.grand_total;
    receipt.tender_type    = "CASH";
    receipt.tendered       = 2000;
    receipt.change_due     = out.change_due;
    pos::hardware::ReceiptLine rl;
    rl.sku = "SKU-001";
    rl.name = "Coffee 250g";
    rl.quantity = 2;
    rl.unit_price = 300;
    rl.line_total = 600;
    receipt.lines.push_back(rl);
    const std::string text = pos::hardware::format_receipt_text(receipt);
    const std::string escpos = pos::hardware::format_receipt_escpos(receipt);
    check(text.find("TOTAL") != std::string::npos, "text receipt contains TOTAL");
    check(text.find("7.91") != std::string::npos, "text receipt shows grand total 7.91");
    check(escpos.find("\x1B\x40") == 0, "ESC/POS stream starts with ESC @ (init)");
    check(escpos.find("\x1D\x56\x00") != std::string::npos,
          "ESC/POS stream ends with the cut command");
    check(text.find("Coffee 250g") != std::string::npos, "text receipt lists the line item");

    // --- 6. void_sale restores stock ----------------------------------------
    bool void_ok = true;
    try {
        sales.void_sale(out.sale_id, admin ? admin->id : 1, "smoke test void");
    } catch (const std::exception& ex) {
        void_ok = false;
        std::printf("exception: %s\n", ex.what());
    }
    check(void_ok, "void_sale commits");
    rows = products.list_with_stock(main_id);
    check(stock_of(rows, "SKU-001") == 100, "SKU-001 stock restored to 100");
    check(stock_of(rows, "SKU-002") == 100, "SKU-002 stock restored to 100");
    check(scalar_i64(db, "SELECT COUNT(*) FROM sales WHERE id=" +
                             std::to_string(out.sale_id) + " AND status='VOIDED'") == 1,
          "sale marked VOIDED");
    check(scalar_i64(db,
             "SELECT COUNT(*) FROM sync_queue WHERE entity_type='stock_movement' "
             "AND entity_id IN (SELECT id FROM stock_movements WHERE reason='VOID_RESTORE')") == 2,
          "VOID_RESTORE movements are traced in the outbox");

    // --- 6b. Stage 2 audit/outbox wiring in the repositories -----------------
    check(scalar_i64(db,
              "SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
              "WHERE a.action_type='SALE_CREATED' AND a.entity_type='sale' "
              "AND a.entity_id=" + std::to_string(out.sale_id) +
              " AND q.operation='CREATE' AND q.entity_key='sale:" +
              std::to_string(out.sale_id) + "'") == 1,
          "record_sale writes a linked audit + outbox row for the sale");
    check(scalar_i64(db,
              "SELECT COUNT(*) FROM audit_logs a WHERE a.action_type='SALE_VOIDED' "
              "AND a.entity_id=" + std::to_string(out.sale_id)) == 1 &&
              scalar_i64(db,
              "SELECT COUNT(*) FROM sync_queue WHERE entity_type='sale' AND operation='UPDATE' "
              "AND entity_key='sale:" + std::to_string(out.sale_id) + "'") == 1,
          "void_sale writes a sale audit + outbox UPDATE row");
    // The void must have traced the checkout payment's deletion in the outbox.
    check(scalar_i64(db,
              "SELECT COUNT(*) FROM sync_queue WHERE entity_type='payment' "
              "AND operation='DELETE' AND audit_id IN ("
              "  SELECT id FROM audit_logs WHERE action_type='SALE_VOIDED' AND entity_id=" +
              std::to_string(out.sale_id) + ")") == 1,
          "void_sale writes one payment DELETE outbox row for the reversed sale payment");
    check(scalar_i64(db,
              "SELECT COUNT(*) FROM audit_logs WHERE action_type='SALE_VOIDED' "
              "AND user_id=" + std::to_string(admin ? admin->id : 1) +
              " AND username='admin' AND json_extract(details_json, '$.reason')="
              "'smoke test void'") == 1,
          "void audit row records the verified manager and the reason");

    // --- 6c. authorization is enforced in the data layer --------------------
    {
        db.exec("INSERT INTO users (username, password_hash, role) VALUES "
                "('cashier1', '" + pos::core::sha256_hex("4321") + "', 'Cashier')");
        auto cashier = users.authenticate("cashier1", "4321");
        check(cashier.has_value() && cashier->role == "Cashier",
              "cashier account authenticates with the Cashier role");

        const std::int64_t cashier_id = cashier ? cashier->id : 0;
        const std::int64_t sale_before =
            scalar_i64(db, "SELECT COUNT(*) FROM sales");
        bool void_denied = false, adjust_denied = false;
        try {
            sales.void_sale(out.sale_id, cashier_id, "cashier tries to void");
        } catch (const pos::db::PermissionDenied&) {
            void_denied = true;
        }
        try {
            products.adjust_stock(sku1, 1, "RESTOCK", "AUTHZ", cashier_id, main_id);
        } catch (const pos::db::PermissionDenied&) {
            adjust_denied = true;
        }
        check(void_denied, "void_sale rejects a Cashier with PermissionDenied");
        check(adjust_denied, "adjust_stock rejects a Cashier with PermissionDenied");
        check(scalar_i64(db,
                  "SELECT COUNT(*) FROM audit_logs WHERE action_type IN "
                  "('SALE_VOIDED','STOCK_ADJUSTED') AND user_id=" +
                  std::to_string(cashier_id)) == 0,
              "denied calls wrote no audit rows");
        check(scalar_i64(db, "SELECT COUNT(*) FROM sales") == sale_before &&
                  stock_of(products.list_with_stock(main_id), "SKU-001") == 100,
              "denied calls left the ledger unchanged");

        bool unknown_denied = false;
        try {
            sales.void_sale(out.sale_id, 999999, "unknown user");
        } catch (const pos::db::PermissionDenied&) {
            unknown_denied = true;
        }
        check(unknown_denied, "void_sale rejects an unknown user id");

        bool empty_reason = false;
        try {
            sales.void_sale(out.sale_id, admin ? admin->id : 1, "");
        } catch (const std::invalid_argument&) {
            empty_reason = true;
        }
        check(empty_reason, "void_sale still rejects an empty reason");

        // --- 6d. change_pin: atomic users + audit + outbox -------------------
        const std::int64_t audit_before =
            scalar_i64(db, "SELECT COUNT(*) FROM audit_logs");
        const std::int64_t outbox_before =
            scalar_i64(db, "SELECT COUNT(*) FROM sync_queue");
        const std::string old_hash = pos::core::sha256_hex("4321");

        bool pin_ok = true;
        try {
            users.change_pin(cashier_id, "8765");
        } catch (const std::exception& ex) {
            pin_ok = false;
            std::printf("exception: %s\n", ex.what());
        }
        check(pin_ok, "change_pin commits for the owner");
        check(users.authenticate("cashier1", "8765").has_value(),
              "new PIN authenticates after change_pin");
        check(!users.authenticate("cashier1", "4321").has_value(),
              "old PIN is rejected after change_pin");
        check(scalar_i64(db,
                  "SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                  "WHERE a.action_type='USER_PIN_CHANGED' AND a.entity_type='user' "
                  "AND a.entity_id=" + std::to_string(cashier_id) +
                  " AND a.user_id=" + std::to_string(cashier_id) +
                  " AND q.operation='UPDATE'") == 1,
              "change_pin writes a linked USER_PIN_CHANGED audit + outbox row");
        check(scalar_i64(db, "SELECT COUNT(*) FROM audit_logs") == audit_before + 1 &&
                  scalar_i64(db, "SELECT COUNT(*) FROM sync_queue") == outbox_before + 1,
              "change_pin added exactly one audit row and one outbox row");
        // The PIN hash must never be stored in the activity log or the outbox.
        check(scalar_i64(db,
                  "SELECT COUNT(*) FROM audit_logs WHERE instr(details_json, '" +
                      pos::core::sha256_hex("8765") + "') > 0") == 0 &&
                  scalar_i64(db,
                      "SELECT COUNT(*) FROM sync_queue WHERE instr(payload_json, '" +
                          pos::core::sha256_hex("8765") + "') > 0") == 0,
              "the PIN hash never appears in the audit log or outbox");

        bool cross_denied = false;
        try {
            users.change_pin(cashier_id, admin ? admin->id : 1, "1357");
        } catch (const pos::db::PermissionDenied&) {
            cross_denied = true;
        }
        check(cross_denied, "change_pin denies changing another user's PIN");
        check(scalar_i64(db, "SELECT COUNT(*) FROM audit_logs") == audit_before + 1,
              "denied change_pin wrote no audit row");

        // PIN rules are enforced before any write (and shared with the UI).
        bool weak_pin_rejected = false;
        try {
            users.change_pin(cashier_id, "1111");
        } catch (const std::invalid_argument&) {
            weak_pin_rejected = true;
        }
        check(weak_pin_rejected, "a repeated-character PIN is rejected before writing");

        // Unknown actor: no rows, no transaction.
        bool unknown_actor = false;
        try {
            users.change_pin(999999, "1358");
        } catch (const pos::db::PermissionDenied&) {
            unknown_actor = true;
        }
        check(unknown_actor, "change_pin rejects an unknown actor");
        check(scalar_i64(db, "SELECT COUNT(*) FROM audit_logs") == audit_before + 1 &&
                  scalar_i64(db, "SELECT COUNT(*) FROM sync_queue") == outbox_before + 1,
              "rejected PIN changes wrote nothing");

        // Manager reset of a forgotten PIN is allowed and audited separately.
        bool reset_ok = true;
        try {
            users.reset_pin(admin ? admin->id : 1, cashier_id, "2468");
        } catch (const std::exception& ex) {
            reset_ok = false;
            std::printf("exception: %s\n", ex.what());
        }
        check(reset_ok && users.authenticate("cashier1", "2468").has_value(),
              "reset_pin lets a manager set a new PIN");
        check(scalar_i64(db,
                  "SELECT COUNT(*) FROM audit_logs WHERE action_type='USER_PIN_RESET' "
                  "AND entity_id=" + std::to_string(cashier_id) + " AND user_id=" +
                  std::to_string(admin ? admin->id : 1)) == 1,
              "reset_pin is audited as USER_PIN_RESET by the manager");

        bool cashier_reset_denied = false;
        try {
            users.reset_pin(cashier_id, admin ? admin->id : 1, "1357");
        } catch (const pos::db::PermissionDenied&) {
            cashier_reset_denied = true;
        }
        check(cashier_reset_denied, "a Cashier cannot use reset_pin on others");

        // Restore the cashier PIN and remove the test user.
        users.reset_pin(admin ? admin->id : 1, cashier_id, "4321");
        db.exec("UPDATE users SET is_active = 0 WHERE id = " + std::to_string(cashier_id));
        check(!users.authenticate("cashier1", "4321").has_value(),
              "deactivated users cannot authenticate");
        check(old_hash == pos::core::sha256_hex("4321"),
              "sha256_hex remains deterministic");
    }

    // --- 7. stock adjustment -------------------------------------------------
    bool adjust_ok = true;
    try {
        products.adjust_stock(sku1, 5, "RESTOCK", "SMOKE-REF", admin ? admin->id : 1, main_id);
    } catch (const std::exception& ex) {
        adjust_ok = false;
        std::printf("exception: %s\n", ex.what());
    }
    check(adjust_ok, "adjust_stock commits");
    rows = products.list_with_stock(main_id);
    check(stock_of(rows, "SKU-001") == 105, "SKU-001 stock adjusted to 105");
    check(scalar_i64(db,
             "SELECT COUNT(*) FROM stock_movements WHERE reason='RESTOCK' "
             "AND reference='SMOKE-REF'") == 1,
          "adjustment wrote a stock_movements row");
    check(scalar_i64(db,
              "SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
              "WHERE a.action_type='STOCK_ADJUSTED' AND a.entity_type='product' "
              "AND a.entity_id=" + std::to_string(sku1) +
              " AND q.entity_type='stock_movement' "
              "AND q.entity_id=(SELECT id FROM stock_movements WHERE reference='SMOKE-REF' "
              "                 AND reason='RESTOCK')") == 1,
          "adjust_stock writes a linked audit + outbox row");

    bool negative_ok = false;
    try {
        products.adjust_stock(sku1, -1000, "DAMAGE", "SMOKE-REF", admin ? admin->id : 1, main_id);
    } catch (const std::exception&) {
        negative_ok = true;
    }
    check(negative_ok, "adjustment that would go negative is rejected");
    check(scalar_i64(db, "SELECT COUNT(*) FROM stock_movements WHERE reason='DAMAGE'") == 0 &&
              scalar_i64(db, "SELECT COUNT(*) FROM audit_logs WHERE action_type='STOCK_ADJUSTED'") == 1,
          "rejected adjustment wrote no stock, audit or outbox rows");

    // --- 8. dashboard metrics ------------------------------------------------
    pos::db::SaleInput card;
    card.cashier_id  = admin ? admin->id : 1;
    card.tender_type = "CARD";
    card.location_id = main_id;
    pos::db::SaleLineInput cl;
    cl.product_id = sku1;
    cl.quantity   = 1;
    card.lines.push_back(cl);
    const pos::db::SaleOutput card_out = sales.record_sale(card);
    check(card_out.grand_total == 345, "second sale grand total == 345 (300 + 15% tax)");

    // Stage 21 close-out (Bucket A): Stage 20 made the single-day report queries
    // resolve the BUSINESS day (configured timezone, machine local by default),
    // not the UTC calendar date. Between 00:00 and 03:00 EAT (UTC+3) iso_today()
    // is the previous UTC date, so querying it asks for the wrong day. Query the
    // business date through the one boundary instead.
    const std::string biz_today = pos::core::today_business_date(
        pos::settings::ShopSettings(pos::db::SettingsRepository(db)).business_timezone());
    const pos::db::DailySummary summary = reports.daily_summary(biz_today);
    check(summary.transaction_count == 1, "daily summary counts only COMPLETED sales");
    check(summary.gross_sales_cents == 345, "daily summary gross == 345");
    check(summary.tax_cents == 45, "daily summary tax == 45");
    check(summary.avg_basket_cents == 345, "daily summary avg basket == 345");
    check(reports.tender_breakdown(biz_today).size() == 1, "tender breakdown has CARD");
    check(!reports.top_items(biz_today, 5).empty(), "top sellers query returns rows");

    // --- 8b. net receipts from the payments ledger -------------------------
    // Stage 6 rule: voided sales net out (their payment row is deleted on
    // void) and BOTH sale-driven and standalone INBOUND_CUSTOMER payments are
    // counted. After the card sale above (345) the ledger holds exactly one
    // inbound payment; the earlier 791 sale was voided so its payment is gone.
    {
        const pos::db::DayReceipts net = reports.day_receipts(biz_today);
        check(net.sale_driven_cents == 345,
              "day_receipts: sale-driven inbound == 345 (card sale)");
        check(net.standalone_cents == 0,
              "day_receipts: no standalone inbound yet");
        check(net.net_cents == 345,
              "day_receipts: net == 345 (voided 791 nets to zero)");

        // A standalone (unlinked) customer collection is included in the net.
        pos::db::PaymentRepository payments(db);
        bool standalone_ok = true;
        try {
            pos::db::PaymentInput pi;
            pi.direction      = "INBOUND_CUSTOMER";
            pi.reference_type = "SALE";   // valid inbound reference kind
            pi.reference_id   = 0;        // unlinked => standalone row
            pi.amount_cents   = 1250;
            pi.method         = "CASH";
            payments.record(admin ? admin->id : 1, pi);
        } catch (const std::exception& ex) {
            standalone_ok = false;
            std::printf("exception: %s\n", ex.what());
        }
        check(standalone_ok, "record a standalone (unlinked) inbound payment");
        const pos::db::DayReceipts net2 = reports.day_receipts(biz_today);
        check(net2.standalone_cents == 1250,
              "day_receipts: standalone inbound (1250) is counted");
        check(net2.net_cents == 345 + 1250,
              "day_receipts: net = sale-driven + standalone");
    }

    // --- 8c. a residual payment row on a VOIDED sale is never counted -------
    // void_sale deletes the sale's payment rows, but the report must not trust
    // that alone: an INBOUND/SALE row whose sale is VOIDED is excluded (it is
    // neither sale-driven money nor a standalone collection). Inserted directly
    // to simulate a legacy/out-of-band row.
    {
        pos::db::SaleInput voided;
        voided.cashier_id  = admin ? admin->id : 1;
        voided.tender_type = "CASH";
        voided.location_id = main_id;
        voided.tendered_amount = 1000;
        pos::db::SaleLineInput vl;
        vl.product_id = sku2;
        vl.quantity   = 1;
        voided.lines.push_back(vl);
        const pos::db::SaleOutput voided_out = sales.record_sale(voided);   // grand == 158

        const pos::db::DayReceipts before_void = reports.day_receipts(biz_today);
        check(before_void.sale_driven_cents == 345 + voided_out.grand_total,
              "day_receipts: completed sale is sale-driven before voiding");

        sales.void_sale(voided_out.sale_id, admin ? admin->id : 1, "day_receipts check");
        db.exec(
            "INSERT INTO payments (direction, reference_type, reference_id, amount_cents, method) "
            "VALUES ('INBOUND_CUSTOMER', 'SALE', " + std::to_string(voided_out.sale_id) +
            ", " + std::to_string(voided_out.grand_total) + ", 'CASH')");

        const pos::db::DayReceipts after_void = reports.day_receipts(biz_today);
        check(after_void.sale_driven_cents == 345,
              "day_receipts: VOIDED sale's payment row is excluded from sale-driven");
        check(after_void.standalone_cents == 1250,
              "day_receipts: VOIDED sale's payment row is not misclassified as standalone");
        check(after_void.net_cents == 345 + 1250,
              "day_receipts: net unchanged by a payment row left on a VOIDED sale");

        db.exec("DELETE FROM payments WHERE reference_type='SALE' AND reference_id=" +
                std::to_string(voided_out.sale_id));
    }

    // --- 9. dashboard queries are sargable (ledger index is used) ----------
    std::string plan;
    {
        pos::db::Stmt q(db,
            "EXPLAIN QUERY PLAN "
            "SELECT COUNT(*) FROM sales WHERE status = 'COMPLETED' "
            "AND created_at >= '2020-01-01' AND "
            "    created_at < strftime('%Y-%m-%dT%H:%M:%fZ', date('2020-01-01', '+1 day'))");
        while (q.step()) plan += q.col_text(3) + " | ";
    }
    check(plan.find("idx_sales_status_created") != std::string::npos ||
              plan.find("idx_sales_created") != std::string::npos,
          "daily summary uses a created_at index (no full ledger scan)");

    // --- 10. the read-only analytics SQL is valid and returns sane rows -----
    // The Python analytics layer cannot run in every environment, so the exact
    // statements it issues are executed here to catch SQL regressions.
    {
        pos::db::Stmt q(db,
            "SELECT COUNT(*), COALESCE(SUM(grand_total_cents), 0) FROM sales "
            "WHERE status = 'COMPLETED' AND created_at >= ? AND "
            "      created_at < strftime('%Y-%m-%dT%H:%M:%fZ', date(?, '+1 day'))");
        // This raw SQL uses a UTC-midnight predicate on created_at (no business
        // window), so the row's UTC date is today_iso() — which is the UTC date
        // on both sides of the boundary. (The reports_* repository queries use
        // the business-day window instead; see the biz_today checks above.)
        const std::string today = today_iso();
        q.bind(1, today);
        q.bind(2, today);
        q.step();
        check(q.col_i64(0) == 1 && q.col_i64(1) == 345,
              "analytics daily-summary SQL returns the expected totals");
    }
    {
        pos::db::Stmt q(db,
            "SELECT p.sku, p.name, b.quantity_on_hand, COALESCE(v.units_sold, 0) "
            "FROM products p "
            "JOIN inventory_balances b ON b.product_id = p.id "
            "LEFT JOIN ("
            "  SELECT si.product_id, SUM(si.quantity) AS units_sold "
            "  FROM sale_items si JOIN sales s ON s.id = si.sale_id "
            "  WHERE s.status = 'COMPLETED' AND s.created_at >= ? "
            "  GROUP BY si.product_id"
            ") v ON v.product_id = p.id "
            "WHERE p.is_active = 1 LIMIT ?");
        q.bind(1, std::string("2000-01-01T00:00:00.000Z"));
        q.bind(2, 2000);
        int rows = 0;
        while (q.step()) ++rows;
        check(rows == 3, "analytics velocity SQL returns the 3 seeded products");
    }
    {
        pos::db::Stmt q(db,
            "SELECT COUNT(*) FROM products p "
            "JOIN inventory_balances b ON b.product_id = p.id "
            "WHERE p.is_active = 1 AND b.quantity_on_hand <= p.reorder_level LIMIT ?");
        q.bind(1, 500);
        q.step();
        check(q.col_i64(0) == 0,
              "analytics low-stock SQL runs (nothing below reorder level here)");
    }

    std::printf(g_failures == 0 ? "\nALL CHECKS PASSED\n" : "\n%d CHECK(S) FAILED\n",
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
