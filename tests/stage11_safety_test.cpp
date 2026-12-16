// Stage 14 verification: safety + reprint foundations.
//
//   * SalesRepository::receipt_for_sale returns the header and lines, for a
//     COMPLETED sale and after it is voided (a voided reprint must still work).
//   * ProductRepository::set_active is manager-only, audited, synced, and takes
//     the product out of checkout lookups without touching stock.
//   * The sample CSV built for each import kind parses with the reader the
//     importer uses (header + one example row).
//
// Run from the repository root:
//   out\build\x64-debug\stage11_safety_test.exe
#include <cstdio>
#include <functional>
#include <string>

#include "core/CsvParser.h"
#include "core/Sha256.h"
#include "db/Authz.h"
#include "db/DatabaseManager.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"
#include "db/UserRepository.h"

using namespace pos::db;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

std::int64_t scalar(DatabaseManager& db, const std::string& sql) {
    return db.scalar_int(sql);
}

std::string error_of(std::function<void()> fn) {
    try { fn(); } catch (const std::exception& ex) { return ex.what(); }
    return "<no exception>";
}

} // namespace

int main() {
    try {
        std::printf("\n-- Stage 14: safety + reprint --\n");
        const std::string db_path = "tests/stage11_safety.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        UserRepository users(db);
        ProductRepository products(db);
        SalesRepository sales(db);
        const std::int64_t main_id = LocationRepository(db).main_location_id();

        const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
        const std::int64_t cashier = users.create_user(admin, "clerk", "4321", "Cashier");

        // A sale with one line so the reprint has real header + line data.
        const std::int64_t pid =
            products.create_electrical(admin,
                [] { pos::core::ElectricalProductInput p;
                     p.sku = "SKT-13A"; p.name = "13A socket";
                     p.cost_price_cents = 1000; p.selling_price_cents = 2000;
                     p.tax_rate_bps = 1500; return p; }(), 10);

        SaleInput in;
        in.cashier_id = cashier;
        in.tender_type = "CASH";
        in.tendered_amount = 3000;
        in.location_id     = main_id;
        in.lines.push_back({pid, 1, 0, 0});
        const SaleOutput out = sales.record_sale(in);

        // --- receipt_for_sale: completed -----------------------------------
        {
            const auto r = sales.receipt_for_sale(out.sale_id);
            check(r.has_value(), "receipt_for_sale returns a completed sale");
            check(r && r->receipt_no == out.receipt_no && r->cashier == "clerk",
                  "receipt carries the receipt number and cashier");
            check(r && r->grand_total_cents == 2300 && r->tax_total_cents == 300,
                  "receipt totals come from the ledger");
            check(r && r->lines.size() == 1 && r->lines[0].quantity == 1 &&
                      r->lines[0].line_total_cents == 2000,
                  "receipt carries the sale lines");
            check(!sales.receipt_for_sale(999999).has_value(),
                  "receipt_for_sale returns nothing for an unknown sale");
        }

        // --- receipt_for_sale: voided reprint ------------------------------
        sales.void_sale(out.sale_id, admin, "stage 14 reprint");
        {
            const auto r = sales.receipt_for_sale(out.sale_id);
            check(r.has_value() && r->status == "VOIDED",
                  "a VOIDED sale can still be reprinted and reports its status");
            check(r && r->lines.size() == 1 && r->grand_total_cents == 2300,
                  "the voided reprint keeps the original totals and lines");
        }

        // --- product set_active --------------------------------------------
        {
            const std::int64_t audit_before =
                scalar(db, "SELECT COUNT(*) FROM audit_logs WHERE action_type='PRODUCT_DEACTIVATED'");
            const std::int64_t stock_before = products.stock_for(pid, main_id);

            const std::string denied = error_of([&] { products.set_active(cashier, pid, false); });
            check(denied.find("product.set_active") != std::string::npos &&
                      denied.find("Manager role required") != std::string::npos,
                  "a Cashier cannot deactivate a product");
            check(products.find_by_sku("SKT-13A").has_value(),
                  "the denied deactivate left the product active");

            products.set_active(admin, pid, false);
            check(!products.find_by_sku("SKT-13A").has_value(),
                  "a deactivated product is gone from checkout lookups");
            check(products.find_electrical(pid).has_value() &&
                      !products.find_electrical(pid)->base.is_active,
                  "the product row is kept, marked inactive");
            check(products.stock_for(pid, main_id) == stock_before,
                  "deactivating does not touch stock");
            check(scalar(db, "SELECT COUNT(*) FROM audit_logs WHERE action_type='PRODUCT_DEACTIVATED'") ==
                      audit_before + 1,
                  "the deactivate is audited");
            check(scalar(db, "SELECT COUNT(*) FROM sync_queue WHERE entity_type='product' "
                             "AND entity_key='product:" + std::to_string(pid) + "'") >= 1,
                  "the deactivate is queued for sync");

            // No-op re-deactivate writes nothing.
            const std::int64_t audit_now = scalar(db, "SELECT COUNT(*) FROM audit_logs");
            products.set_active(admin, pid, false);
            check(scalar(db, "SELECT COUNT(*) FROM audit_logs") == audit_now,
                  "a no-op deactivate records nothing");

            products.set_active(admin, pid, true);
            check(products.find_by_sku("SKT-13A").has_value(),
                  "reactivating restores the checkout lookup");
        }

        // --- sample CSV documents the importer's header rules --------------
        {
            const char* products_sample =
                "sku,name,cost_price_cents,selling_price_cents,tax_rate_bps,reorder_level,"
                "opening_stock,unit_type,brand,nominal_voltage,current_or_wattage,category,supplier\n"
                "SKT-13A,13A socket,1000,2000,1500,10,50,PCS,Schneider,230V,13A,Wiring,Apex Cables\n";
            const char* categories_sample = "name,description\nTools,Hand tools and testers\n";
            const char* suppliers_sample =
                "name,phone,contact_person,payment_terms_days,notes\n"
                "Apex Cables,0700 000 111,Jane Doe,30,Main cable supplier\n";

            const auto p = pos::core::parse_csv(products_sample);
            check(p.error.empty() && p.header.size() == 13 && p.rows.size() == 1 &&
                      p.rows[0].fields.size() == 13,
                  "products sample has 13 header columns and one matching example row");

            const auto c = pos::core::parse_csv(categories_sample);
            check(c.error.empty() && c.header.size() == 2 && c.rows.size() == 1,
                  "categories sample has 2 columns and one example row");

            const auto s = pos::core::parse_csv(suppliers_sample);
            check(s.error.empty() && s.header.size() == 5 && s.rows.size() == 1,
                  "suppliers sample has 5 columns and one example row");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 14 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
