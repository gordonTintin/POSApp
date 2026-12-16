// Stage 3 verification: electrical catalog repositories.
//
//   * CategoryRepository: create/list/find/update/set_active, authorization,
//     validation, legacy display-text sync, idempotent activation.
//   * SupplierRepository: create/update/contacts/terms, authorization,
//     validation, balance columns never written.
//   * ProductRepository electrical: create with opening stock, update,
//     filters, lookup by barcode/SKU, unit types, validation, atomic audit +
//     outbox rows, rollback leaving zero partial rows.
//
// Run from the repository root:
//   out\build\x64-debug\stage3_catalog_test.exe
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/ElectricalProduct.h"
#include "core/Sha256.h"
#include "db/Authz.h"
#include "db/CategoryRepository.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/Stmt.h"
#include "db/SupplierRepository.h"
#include "db/Transaction.h"
#include "db/UserRepository.h"

using namespace pos::db;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) {
        std::printf("ok   : %s\n", what.c_str());
    } else {
        ++g_failures;
        std::printf("FAIL : %s\n", what.c_str());
    }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

std::string open_fresh(const std::string& name) {
    const std::string p = "tests/stage3_" + name + ".db";
    remove_db(p);
    return p;
}

// Fresh database at the base schema + all migrations, with an admin Manager
// (id 1, seeded) and a Cashier (returned id).
struct Fixture {
    std::string path;
    DatabaseManager db;
    CategoryRepository categories;
    SupplierRepository suppliers;
    ProductRepository products;
    std::int64_t cashier_id = 0;

    explicit Fixture(const std::string& name)
        : path(open_fresh(name)), db(path), categories(db), suppliers(db), products(db) {
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        db.exec("INSERT INTO users (username, password_hash, role) VALUES ('cashier', '" +
                pos::core::sha256_hex("1111") + "', 'Cashier')");
        Stmt q(db, "SELECT id FROM users WHERE username='cashier'");
        if (q.step()) cashier_id = q.col_i64(0);
    }
    ~Fixture() { remove_db(path); }

    std::int64_t scalar(const std::string& sql) { return db.scalar_int(sql); }
    std::int64_t audit_count(const std::string& action) {
        return db.scalar_int("SELECT COUNT(*) FROM audit_logs WHERE action_type='" + action + "'");
    }
    std::int64_t outbox_count() { return db.scalar_int("SELECT COUNT(*) FROM sync_queue"); }
    std::string text(const std::string& sql) {
        Stmt s(db, sql);
        return s.step() ? s.col_text(0) : std::string("<none>");
    }
};

constexpr std::int64_t kManager = 1;

pos::core::ElectricalProductInput make_product(const std::string& sku, const std::string& name) {
    pos::core::ElectricalProductInput in;
    in.sku                 = sku;
    in.name                = name;
    in.cost_price_cents    = 1500;
    in.selling_price_cents = 2499;
    in.tax_rate_bps        = 1500;
    in.reorder_level       = 5;
    in.unit_type           = "PCS";
    return in;
}

// Returns the message of the exception thrown by f, or "<no exception>".
template <typename F>
std::string error_of(F&& f) {
    try {
        f();
    } catch (const std::exception& ex) {
        return ex.what();
    }
    return "<no exception>";
}

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.rfind(prefix, 0) == 0;
}

std::int64_t suppliers_active_count(Fixture& f) {
    return static_cast<std::int64_t>(f.suppliers.list(/*include_inactive=*/false).size());
}

} // namespace

// ---------------------------------------------------------------------------
// 1. Categories
// ---------------------------------------------------------------------------
static void test_categories() {
    std::printf("\n-- categories --\n");
    Fixture f("categories");

    const std::int64_t seed_audit = f.audit_count("CATEGORY_CREATED");
    const std::int64_t seed_outbox = f.outbox_count();

    const std::int64_t wiring = f.categories.create(kManager, "Obsolete Stock", "Clearance items");
    check(wiring > 0, "manager creates a category");
    check(f.audit_count("CATEGORY_CREATED") == seed_audit + 1, "create writes one CATEGORY_CREATED audit row");
    check(f.outbox_count() == seed_outbox + 1, "create writes one outbox row");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                   "WHERE a.action_type='CATEGORY_CREATED' AND a.entity_type='category' "
                   "AND a.entity_id=" + std::to_string(wiring) +
                   " AND a.username='admin' AND a.user_id=" + std::to_string(kManager) +
                   " AND q.operation='CREATE' AND q.entity_key='category:" +
                   std::to_string(wiring) + "'") == 1,
          "audit and outbox rows are linked for the new category");
    const auto payload = nlohmann::json::parse(
        f.text("SELECT payload_json FROM sync_queue WHERE entity_type='category' AND entity_id=" +
               std::to_string(wiring)), nullptr, false);
    check(!payload.is_discarded() && payload.value("name", "") == "Obsolete Stock",
          "outbox payload carries the category name");

    // 'Lighting' is seeded by migration v7; finding it must not disturb it.
    const auto seeded = f.categories.find_by_name("Lighting");
    check(seeded.has_value() && !seeded->description.empty() &&
              seeded->id != wiring,
          "read-only lookup finds a seeded category");

    const auto found = f.categories.find_by_name("Obsolete Stock");
    check(found.has_value() && found->id == wiring && found->description == "Clearance items",
          "find_by_name returns the created category");

    const auto all = f.categories.list();
    bool seed_defaults = false, has_wiring = false;
    for (const auto& c : all) {
        if (c.name == "Uncategorised") seed_defaults = true;
        if (c.name == "Obsolete Stock") has_wiring = true;
    }
    check(seed_defaults && has_wiring && all.size() >= 2, "list returns seeded and new categories");

    std::string denied = error_of([&] { f.categories.create(f.cashier_id, "Denied", ""); });
    check(starts_with(denied, "category.create:") && denied.find("Manager role required") != std::string::npos,
          "cashier cannot create a category (" + denied + ")");
    check(f.categories.find_by_name("Denied") == std::nullopt, "denied create wrote nothing");

    check(starts_with(error_of([&] { f.categories.create(kManager, "  ", ""); }),
                      "category_repository: name must not be empty"),
          "empty category name rejected");
    check(starts_with(error_of([&] { f.categories.create(kManager, "Obsolete Stock", ""); }),
                      "category_repository: a category named 'Obsolete Stock' already exists"),
          "duplicate category name rejected");
    check(f.audit_count("CATEGORY_CREATED") == seed_audit + 1,
          "rejected/denied creates wrote no audit rows");

    // Rename: products.category (legacy display text) follows the new name.
    const pos::core::ElectricalProductInput lamp = make_product("LAMP-1", "LED lamp");
    auto lamp_in = lamp;
    lamp_in.category_id = wiring;
    const std::int64_t lamp_id = f.products.create_electrical(kManager, lamp_in);
    check(f.text("SELECT category FROM products WHERE id=" + std::to_string(lamp_id)) == "Obsolete Stock",
          "product stores the legacy category text on create");

    f.categories.update(kManager, wiring, "Obsolete & Clearance", "Clearance items");
    check(f.audit_count("CATEGORY_UPDATED") == 1, "update writes a CATEGORY_UPDATED audit row");
    check(f.text("SELECT category FROM products WHERE id=" + std::to_string(lamp_id)) ==
              "Obsolete & Clearance",
          "category rename keeps products.category in sync");
    check(starts_with(error_of([&] { f.categories.update(kManager, 999999, "X", ""); }),
                      "category_repository: update: unknown category id=999999"),
          "updating an unknown category is rejected");

    // set_active: audited when it changes, a no-op when repeated.
    const std::int64_t deact_before = f.audit_count("CATEGORY_DEACTIVATED");
    f.categories.set_active(kManager, wiring, false);
    check(f.audit_count("CATEGORY_DEACTIVATED") == deact_before + 1, "deactivate is audited");
    f.categories.set_active(kManager, wiring, false);
    check(f.audit_count("CATEGORY_DEACTIVATED") == deact_before + 1,
          "repeating deactivate is a no-op (no extra audit row)");
    bool only_active = true;
    for (const auto& c : f.categories.list(/*include_inactive=*/false))
        if (c.id == wiring) only_active = false;
    check(only_active, "inactive categories are hidden from the active list");
    f.categories.set_active(kManager, wiring, true);
    check(f.categories.find_by_id(wiring)->is_active, "reactivate restores the category");

    check(starts_with(error_of([&] { f.categories.set_active(f.cashier_id, wiring, false); }),
                      "category.set_active:"),
          "cashier cannot change category state");
}

// ---------------------------------------------------------------------------
// 2. Suppliers
// ---------------------------------------------------------------------------
static void test_suppliers() {
    std::printf("\n-- suppliers --\n");
    Fixture f("suppliers");

    SupplierInput in;
    in.name               = "Volt Traders";
    in.phone              = "0700 000 111";
    in.contact_person     = "Juma";
    in.payment_terms_days = 30;
    in.notes              = "Net 30";

    const std::int64_t volt = f.suppliers.create(kManager, in);
    check(volt > 0, "manager creates a supplier");
    check(f.audit_count("SUPPLIER_CREATED") == 1, "create writes a SUPPLIER_CREATED audit row");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                   "WHERE a.action_type='SUPPLIER_CREATED' AND a.entity_id=" +
                   std::to_string(volt) + " AND q.entity_key='supplier:" +
                   std::to_string(volt) + "'") == 1,
          "supplier audit and outbox rows are linked");

    const auto s = f.suppliers.find_by_id(volt);
    check(s.has_value() && s->name == "Volt Traders" && s->phone == "0700 000 111" &&
              s->contact_person == "Juma" && s->payment_terms_days == 30 &&
              s->balance_due_cents == 0,
          "supplier fields round-trip");

    SupplierInput bad;
    bad.name = "";
    check(starts_with(error_of([&] { f.suppliers.create(kManager, bad); }),
                      "supplier_repository: name must not be empty"),
          "empty supplier name rejected");
    SupplierInput neg = in;
    neg.name = "Other";
    neg.payment_terms_days = -5;
    check(starts_with(error_of([&] { f.suppliers.create(kManager, neg); }),
                      "supplier_repository: payment_terms_days must be >= 0"),
          "negative payment terms rejected");
    check(starts_with(error_of([&] { f.suppliers.create(kManager, in); }),
                      "supplier_repository: a supplier named 'Volt Traders' already exists"),
          "duplicate supplier name rejected");
    check(starts_with(error_of([&] { f.suppliers.create(f.cashier_id, neg); }),
                      "supplier.create:"),
          "cashier cannot create a supplier");

    SupplierInput edit = in;
    edit.name              = "Volt Traders Ltd";
    edit.payment_terms_days = 45;
    f.suppliers.update(kManager, volt, edit);
    check(f.audit_count("SUPPLIER_UPDATED") == 1, "update writes a SUPPLIER_UPDATED audit row");
    const auto edited = f.suppliers.find_by_id(volt);
    check(edited->name == "Volt Traders Ltd" && edited->payment_terms_days == 45,
          "supplier update persists");

    // balance_due_cents is owned by the payments stage: it must not move.
    f.db.exec("UPDATE suppliers SET balance_due_cents = 5000 WHERE id=" + std::to_string(volt));
    f.suppliers.update(kManager, volt, edit);
    check(f.suppliers.find_by_id(volt)->balance_due_cents == 5000,
          "supplier update never overwrites balance_due_cents");

    f.suppliers.set_active(kManager, volt, false);
    check(suppliers_active_count(f) == 0, "deactivated supplier is hidden from the active list");
    f.suppliers.set_active(kManager, volt, true);
    check(suppliers_active_count(f) == 1, "reactivated supplier is listed again");
}

// helper defined above with the fixtures

// ---------------------------------------------------------------------------
// 3. Electrical products
// ---------------------------------------------------------------------------
static void test_products() {
    std::printf("\n-- electrical products --\n");
    Fixture f("products");

    const std::int64_t wiring = f.categories.create(kManager, "Safety", "");
    SupplierInput sup;
    sup.name = "Volt Traders";
    const std::int64_t supplier = f.suppliers.create(kManager, sup);

    pos::core::ElectricalProductInput socket;
    socket.sku                 = "SKT-13A";
    socket.barcode             = "6291000000011";
    socket.name                = "13A double socket";
    socket.category_id         = wiring;
    socket.supplier_id         = supplier;
    socket.unit_type           = "PCS";
    socket.nominal_voltage     = "230V";
    socket.current_or_wattage  = "13A";
    socket.brand               = "Schneider";
    socket.cost_price_cents    = 18000;
    socket.selling_price_cents = 24500;
    socket.tax_rate_bps        = 1600;
    socket.reorder_level       = 10;

    const std::int64_t socket_id = f.products.create_electrical(kManager, socket, 24);
    check(socket_id > 0, "manager creates an electrical product");
    const auto created = f.products.find_electrical(socket_id);
    check(created.has_value() && created->base.sku == "SKT-13A" &&
              created->unit_type == "PCS" && created->nominal_voltage == "230V" &&
              created->current_or_wattage == "13A" && created->brand == "Schneider" &&
              created->category_name == "Safety" && created->supplier_name == "Volt Traders",
          "electrical metadata round-trips");
    check(created->base.cost_price_cents == 18000 && created->base.selling_price_cents == 24500 &&
              created->base.tax_rate_bps == 1600 && created->base.reorder_level == 10,
          "canonical *_cents prices and reorder level stored exactly");
    check(created->quantity_on_hand == 24, "opening stock recorded as whole units");
    check(f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                   std::to_string(socket_id)) == 24,
          "opening stock written to inventory_balances");

    check(f.audit_count("PRODUCT_CREATED") == 1, "create writes a PRODUCT_CREATED audit row");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs a JOIN sync_queue q ON q.audit_id=a.id "
                   "WHERE a.action_type='PRODUCT_CREATED' AND a.entity_id=" +
                   std::to_string(socket_id) + " AND q.operation='CREATE' AND q.entity_key='product:" +
                   std::to_string(socket_id) + "'") == 1,
          "product audit and outbox rows are linked");
    const auto outbox = nlohmann::json::parse(
        f.text("SELECT payload_json FROM sync_queue WHERE entity_type='product' AND entity_id=" +
               std::to_string(socket_id)), nullptr, false);
    check(!outbox.is_discarded() && outbox.value("unit_type", "") == "PCS" &&
              outbox.value("selling_price_cents", 0) == 24500 &&
              outbox.value("brand", "") == "Schneider",
          "outbox payload carries the electrical metadata and cents price");

    // Lookups used by checkout still work.
    const auto by_barcode = f.products.find_by_barcode("6291000000011");
    const auto by_sku     = f.products.find_by_sku("SKT-13A");
    check(by_barcode.has_value() && by_sku.has_value() &&
              by_barcode->selling_price_cents == 24500,
          "barcode and SKU lookups resolve the new product");
    check(!f.products.search("Schneider").empty(), "search matches electrical brand text");
    check(!f.products.search("13A").empty(), "search matches current/wattage text");

    // A cable sold by the metre, plus a product without category/supplier.
    auto cable = make_product("CBL-2.5", "2.5mm cable");
    cable.unit_type = "METER";
    cable.category_id = wiring;
    const std::int64_t cable_id = f.products.create_electrical(kManager, cable, 100);
    check(f.products.find_electrical(cable_id)->unit_type == "METER", "METER unit type accepted");
    auto loose = make_product("MISC-1", "Untagged item");
    const std::int64_t loose_id = f.products.create_electrical(kManager, loose);
    const auto loose_e = f.products.find_electrical(loose_id);
    check(loose_e.has_value() && loose_e->category_id == 0 && loose_e->supplier_id == 0 &&
              loose_e->category_name.empty() && loose_e->quantity_on_hand == 0,
          "product without category/supplier has no stock row and no links");

    // Filters shared with the inventory page.
    const auto in_wiring = f.products.list_electrical(false, wiring, 0);
    const auto from_supplier = f.products.list_electrical(false, 0, supplier);
    check(in_wiring.size() == 2, "category filter returns the two linked products");
    check(from_supplier.size() == 1 && from_supplier[0].base.id == socket_id,
          "supplier filter returns the supplier's product");

    // update: change specs and price.
    pos::core::ElectricalProductInput edit = socket;
    edit.selling_price_cents = 25900;
    edit.brand               = "Schneider Electric";
    edit.unit_type           = "PACK";           // e.g. now sold as a boxed pack
    edit.supplier_id         = 0;
    f.products.update_electrical(kManager, socket_id, edit);
    const auto updated = f.products.find_electrical(socket_id);
    check(updated->base.selling_price_cents == 25900 && updated->brand == "Schneider Electric" &&
              updated->unit_type == "PACK" && updated->supplier_name.empty(),
          "product update persists electrical and pricing changes");
    check(f.audit_count("PRODUCT_UPDATED") == 1, "update writes a PRODUCT_UPDATED audit row");
    const auto upd_audit = nlohmann::json::parse(
        f.text("SELECT details_json FROM audit_logs WHERE action_type='PRODUCT_UPDATED'"),
        nullptr, false);
    check(!upd_audit.is_discarded() &&
              upd_audit.value("selling_price_before", 0) == 24500 &&
              upd_audit.value("selling_price_after", 0) == 25900,
          "update audit records the price change");
    check(f.scalar("SELECT quantity_on_hand FROM inventory_balances WHERE product_id=" +
                   std::to_string(socket_id)) == 24,
          "editing a product never touches its stock");

    // Validation.
    const std::int64_t audit_before = f.audit_count("PRODUCT_CREATED");
    auto bad_unit = make_product("SKU-BAD1", "Bad unit");
    bad_unit.unit_type = "KG";
    check(error_of([&] { f.products.create_electrical(kManager, bad_unit); }).find(
              "unknown unit_type 'KG'") != std::string::npos,
          "unknown unit type rejected");
    auto neg_price = make_product("SKU-BAD2", "Negative price");
    neg_price.selling_price_cents = -1;
    check(error_of([&] { f.products.create_electrical(kManager, neg_price); }).find(
              "prices must be >= 0") != std::string::npos,
          "negative price rejected");
    auto bad_tax = make_product("SKU-BAD3", "Bad tax");
    bad_tax.tax_rate_bps = 10001;
    check(error_of([&] { f.products.create_electrical(kManager, bad_tax); }).find(
              "tax_rate_bps must be within 0..10000") != std::string::npos,
          "out-of-range tax rejected");
    auto bad_reorder = make_product("SKU-BAD4", "Bad reorder");
    bad_reorder.reorder_level = -2;
    check(error_of([&] { f.products.create_electrical(kManager, bad_reorder); }).find(
              "reorder_level must be >= 0") != std::string::npos,
          "negative reorder level rejected");
    check(error_of([&] { f.products.create_electrical(kManager, socket); }).find(
              "sku 'SKT-13A' already exists") != std::string::npos,
          "duplicate SKU rejected");
    auto dup_barcode = make_product("SKU-BAD5", "Dup barcode");
    dup_barcode.barcode = "6291000000011";
    check(error_of([&] { f.products.create_electrical(kManager, dup_barcode); }).find(
              "barcode '6291000000011' already exists") != std::string::npos,
          "duplicate barcode rejected");
    auto bad_cat = make_product("SKU-BAD6", "Bad category");
    bad_cat.category_id = 999999;
    check(error_of([&] { f.products.create_electrical(kManager, bad_cat); }).find(
              "unknown or inactive category id=999999") != std::string::npos,
          "unknown category rejected");
    check(f.audit_count("PRODUCT_CREATED") == audit_before,
          "rejected creates wrote no audit rows");

    // Authorization.
    auto cashier_product = make_product("SKU-CSH", "Cashier product");
    check(starts_with(error_of([&] { f.products.create_electrical(f.cashier_id, cashier_product); }),
                      "product.create:"),
          "cashier cannot create a product");
    check(starts_with(error_of([&] { f.products.update_electrical(f.cashier_id, socket_id, edit); }),
                      "product.update:"),
          "cashier cannot update a product");
    check(f.products.search("SKU-CSH").empty(), "denied create wrote nothing");

    // Deactivating is always allowed even if the linked category was retired,
    // but re-linking to an inactive category while active is rejected.
    f.categories.set_active(kManager, wiring, false);
    auto relink = cable;
    relink.category_id = wiring;
    check(error_of([&] { f.products.update_electrical(kManager, cable_id, relink); }).find(
              "unknown or inactive category id=") != std::string::npos,
          "active product cannot be linked to an inactive category");
}

// ---------------------------------------------------------------------------
// 4. Rollback: a failing catalog write leaves zero partial rows
// ---------------------------------------------------------------------------
static void test_rollback() {
    std::printf("\n-- rollback on error --\n");
    Fixture f("rollback");

    const std::int64_t products_before = f.scalar("SELECT COUNT(*) FROM products");
    const std::int64_t audit_before    = f.scalar("SELECT COUNT(*) FROM audit_logs");
    const std::int64_t outbox_before   = f.scalar("SELECT COUNT(*) FROM sync_queue");
    const std::int64_t cats_before     = f.scalar("SELECT COUNT(*) FROM categories");

    // (a) The audit/outbox write itself fails after the product row is written:
    //     the whole unit of work must roll back.
    f.db.exec("CREATE TEMP TRIGGER fail_audit BEFORE INSERT ON audit_logs "
              "BEGIN SELECT RAISE(ABORT, 'simulated catalog failure'); END;");
    auto p1 = make_product("RB-1", "Rollback one");
    bool caught = false;
    try {
        f.products.create_electrical(kManager, p1, 5);
    } catch (const std::exception& ex) {
        caught = true;
        check(std::string(ex.what()).find("catalog failure") != std::string::npos,
              "failure surfaces the underlying error");
    }
    check(caught, "catalog create fails when the audit write fails");
    check(f.scalar("SELECT COUNT(*) FROM products") == products_before,
          "product row rolled back");
    check(f.scalar("SELECT COUNT(*) FROM inventory_balances WHERE product_id NOT IN "
                   "(SELECT id FROM products)") == 0,
          "opening stock row rolled back");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_before &&
              f.outbox_count() == outbox_before,
          "no partial audit or outbox rows");
    check(!in_transaction(f.db), "no transaction left open after the failure");
    f.db.exec("DROP TRIGGER temp.fail_audit;");

    // (b) A category create that fails on the outbox insert is atomic too.
    f.db.exec("CREATE TEMP TRIGGER fail_outbox BEFORE INSERT ON sync_queue "
              "BEGIN SELECT RAISE(ABORT, 'simulated outbox failure'); END;");
    caught = false;
    try {
        f.categories.create(kManager, "Should Vanish", "");
    } catch (const std::exception&) {
        caught = true;
    }
    check(caught, "category create fails when the outbox write fails");
    check(f.scalar("SELECT COUNT(*) FROM categories") == cats_before,
          "category row rolled back");
    check(f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_before,
          "category audit row rolled back (audit is written after outbox validation and in the same tx)");
    check(f.outbox_count() == outbox_before, "no outbox rows");
    f.db.exec("DROP TRIGGER temp.fail_outbox;");

    // (c) The connection works normally afterwards.
    const std::int64_t ok_id = f.products.create_electrical(kManager, p1, 5);
    check(ok_id > 0 && f.scalar("SELECT COUNT(*) FROM audit_logs") == audit_before + 1,
          "a clean retry after rollback commits exactly one product");
}

int main() {
    try {
        test_categories();
        test_suppliers();
        test_products();
        test_rollback();
        std::printf(g_failures == 0 ? "\nALL STAGE 3 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
