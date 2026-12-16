#include "ProductRepository.h"

#include "Authz.h"
#include "LocationRepository.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <stdexcept>

namespace pos::db {
namespace {

pos::core::Product read_product(Stmt& q) {
    pos::core::Product p;
    p.id                 = q.col_i64(0);
    p.sku                = q.col_text(1);
    p.barcode            = q.col_text(2);
    p.name               = q.col_text(3);
    p.category           = q.col_text(4);
    p.cost_price_cents   = q.col_i64(5);
    p.selling_price_cents = q.col_i64(6);
    p.tax_rate_bps       = q.col_i64(7);
    p.reorder_level      = q.col_i64(8);
    p.is_active          = q.col_i64(9) != 0;
    return p;
}

constexpr const char* kProductCols =
    "id, sku, COALESCE(barcode,''), name, COALESCE(category,''), "
    "cost_price_cents, selling_price_cents, tax_rate_bps, reorder_level, is_active";

// Base columns plus the electrical metadata; the category display text always
// comes from the categories table so a rename can never leave a stale label.
constexpr const char* kElectricalCols =
    "p.id, p.sku, COALESCE(p.barcode,''), p.name, COALESCE(c.name,''), "
    "p.cost_price_cents, p.selling_price_cents, p.tax_rate_bps, p.reorder_level, p.is_active, "
    "COALESCE(b.quantity_on_hand,0), "
    "COALESCE(p.category_id,0), COALESCE(p.supplier_id,0), "
    "COALESCE(c.name,''), COALESCE(s.name,''), "
    "COALESCE(p.unit_type,'PCS'), COALESCE(p.nominal_voltage,''), "
    "COALESCE(p.current_or_wattage,''), COALESCE(p.brand,'')";

constexpr const char* kElectricalFrom =
    " FROM products p "
    " LEFT JOIN categories c ON c.id = p.category_id "
    " LEFT JOIN suppliers s ON s.id = p.supplier_id "
    // The catalog shows the Main balance: one row per product there, so a
    // second location never doubles the displayed quantity (17a-1).
    " LEFT JOIN inventory_balances b ON b.product_id = p.id "
    "      AND b.location_id = (SELECT id FROM locations WHERE name = 'Main') ";

pos::core::ElectricalProduct read_electrical(Stmt& q) {
    pos::core::ElectricalProduct e;
    e.base                = read_product(q);
    e.quantity_on_hand    = q.col_i64(10);
    e.category_id         = q.col_i64(11);
    e.supplier_id         = q.col_i64(12);
    e.category_name       = q.col_text(13);
    e.supplier_name       = q.col_text(14);
    e.unit_type           = q.col_text(15);
    e.nominal_voltage     = q.col_text(16);
    e.current_or_wattage  = q.col_text(17);
    e.brand               = q.col_text(18);
    return e;
}

// Caller-side validation errors; a stable message prefix lets tests assert on
// them while the class stays std::invalid_argument for generic handling.
struct ValidationError : std::invalid_argument {
    explicit ValidationError(const std::string& what) : std::invalid_argument(what) {}
};

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

void validate_input(const pos::core::ElectricalProductInput& in) {
    if (trim(in.sku).empty())
        throw ValidationError("product_repository: sku must not be empty");
    if (trim(in.name).empty())
        throw ValidationError("product_repository: name must not be empty");
    if (!pos::core::is_valid_unit_type(in.unit_type))
        throw ValidationError("product_repository: unknown unit_type '" + in.unit_type + "'");
    if (in.cost_price_cents < 0 || in.selling_price_cents < 0)
        throw ValidationError("product_repository: prices must be >= 0");
    if (in.tax_rate_bps < 0 || in.tax_rate_bps > 10000)
        throw ValidationError("product_repository: tax_rate_bps must be within 0..10000");
    if (in.reorder_level < 0)
        throw ValidationError("product_repository: reorder_level must be >= 0");
    if (in.category_id < 0 || in.supplier_id < 0)
        throw ValidationError("product_repository: bad category/supplier id");
}

void ensure_references_exist(DatabaseManager& db, const pos::core::ElectricalProductInput& in,
                             bool require_active) {
    if (in.category_id != 0) {
        Stmt q(db, require_active
                       ? "SELECT 1 FROM categories WHERE id = ?1 AND is_active = 1"
                       : "SELECT 1 FROM categories WHERE id = ?1");
        q.bind(1, in.category_id);
        if (!q.step())
            throw ValidationError("product_repository: unknown or inactive category id=" +
                                  std::to_string(in.category_id));
    }
    if (in.supplier_id != 0) {
        Stmt q(db, require_active
                       ? "SELECT 1 FROM suppliers WHERE id = ?1 AND is_active = 1"
                       : "SELECT 1 FROM suppliers WHERE id = ?1");
        q.bind(1, in.supplier_id);
        if (!q.step())
            throw ValidationError("product_repository: unknown or inactive supplier id=" +
                                  std::to_string(in.supplier_id));
    }
}

void ensure_sku_barcode_free(DatabaseManager& db, const pos::core::ElectricalProductInput& in,
                             std::int64_t exclude_id) {
    {
        Stmt q(db, "SELECT id FROM products WHERE sku = ?1 AND id <> ?2");
        q.bind(1, trim(in.sku));
        q.bind(2, exclude_id);
        if (q.step())
            throw ValidationError("product_repository: sku '" + trim(in.sku) +
                                  "' already exists");
    }
    if (!trim(in.barcode).empty()) {
        Stmt q(db, "SELECT id FROM products WHERE barcode = ?1 AND id <> ?2");
        q.bind(1, trim(in.barcode));
        q.bind(2, exclude_id);
        if (q.step())
            throw ValidationError("product_repository: barcode '" + trim(in.barcode) +
                                  "' already exists");
    }
}

std::string category_name(DatabaseManager& db, std::int64_t category_id) {
    if (category_id == 0) return {};
    Stmt q(db, "SELECT name FROM categories WHERE id = ?1");
    q.bind(1, category_id);
    return q.step() ? q.col_text(0) : std::string();
}

nlohmann::json electrical_json(const pos::core::ElectricalProduct& e) {
    return nlohmann::json{
        {"id", e.base.id}, {"sku", e.base.sku}, {"barcode", e.base.barcode},
        {"name", e.base.name}, {"category_id", e.category_id},
        {"category", e.category_name}, {"supplier_id", e.supplier_id},
        {"supplier", e.supplier_name}, {"unit_type", e.unit_type},
        {"nominal_voltage", e.nominal_voltage},
        {"current_or_wattage", e.current_or_wattage}, {"brand", e.brand},
        {"cost_price_cents", e.base.cost_price_cents},
        {"selling_price_cents", e.base.selling_price_cents},
        {"tax_rate_bps", e.base.tax_rate_bps},
        {"reorder_level", e.base.reorder_level},
        {"is_active", e.base.is_active}};
}

} // namespace

std::optional<pos::core::Product> ProductRepository::find_by_barcode(const std::string& barcode) {
    if (barcode.empty()) return std::nullopt;
    Stmt q(db_, std::string("SELECT ") + kProductCols +
                " FROM products WHERE barcode = ?1 AND is_active = 1");
    q.bind(1, barcode);
    if (!q.step()) return std::nullopt;
    return read_product(q);
}

std::optional<pos::core::Product> ProductRepository::find_by_sku(const std::string& sku) {
    if (sku.empty()) return std::nullopt;
    Stmt q(db_, std::string("SELECT ") + kProductCols +
                " FROM products WHERE sku = ?1 AND is_active = 1");
    q.bind(1, sku);
    if (!q.step()) return std::nullopt;
    return read_product(q);
}

std::vector<pos::core::Product> ProductRepository::search(const std::string& query, int limit) {
    std::vector<pos::core::Product> out;
    if (query.empty()) return out;
    if (limit <= 0) limit = 20;

    // Also match electrical metadata (brand, voltage, wattage) so a cashier
    // can find "13A socket" or "Schneider" without knowing the SKU.
    Stmt q(db_, std::string("SELECT ") + kProductCols +
                " FROM products WHERE is_active = 1 "
                "AND (sku LIKE ?1 OR name LIKE ?1 OR COALESCE(barcode,'') LIKE ?1 "
                "     OR COALESCE(brand,'') LIKE ?1 OR COALESCE(nominal_voltage,'') LIKE ?1 "
                "     OR COALESCE(current_or_wattage,'') LIKE ?1) "
                "ORDER BY name LIMIT ?2");
    q.bind(1, "%" + query + "%");
    q.bind(2, limit);
    while (q.step()) out.push_back(read_product(q));
    return out;
}

std::vector<ProductStock> ProductRepository::list_with_stock(std::int64_t location_id) {
    std::vector<ProductStock> out;
    Stmt q(db_,
        "SELECT p.id, p.sku, COALESCE(p.barcode,''), p.name, COALESCE(c.name,''), "
        "       p.cost_price_cents, p.selling_price_cents, p.tax_rate_bps, p.reorder_level, p.is_active, "
        "       COALESCE(b.quantity_on_hand, 0), "
        "       COALESCE(p.category_id,0), COALESCE(p.supplier_id,0), "
        "       COALESCE(c.name,''), COALESCE(s.name,''), "
        "       COALESCE(p.unit_type,'PCS'), COALESCE(p.nominal_voltage,''), "
        "       COALESCE(p.current_or_wattage,''), COALESCE(p.brand,'')" +
        std::string(kElectricalFrom) +
        "ORDER BY p.name");
    while (q.step()) {
        ProductStock row;
        row.product            = read_product(q);
        row.quantity_on_hand   = q.col_i64(10);
        row.category_id        = q.col_i64(11);
        row.supplier_id        = q.col_i64(12);
        row.category_name      = q.col_text(13);
        row.supplier_name      = q.col_text(14);
        row.unit_type          = q.col_text(15);
        row.nominal_voltage    = q.col_text(16);
        row.current_or_wattage = q.col_text(17);
        row.brand              = q.col_text(18);
        out.push_back(row);
    }
    return out;
}

std::int64_t ProductRepository::stock_for(std::int64_t product_id, std::int64_t location_id) {
    Stmt q(db_,
        "SELECT COALESCE(quantity_on_hand, 0) FROM inventory_balances "
        "WHERE product_id = ?1 AND location_id = ?2");
    q.bind(1, product_id);
    q.bind(2, location_id);
    return q.step() ? q.col_i64(0) : 0;
}

// ---------------------------------------------------------------------------
// Electrical catalog reads
// ---------------------------------------------------------------------------
std::vector<pos::core::ElectricalProduct> ProductRepository::list_electrical(
    bool include_inactive, std::int64_t category_id, std::int64_t supplier_id) {
    std::vector<pos::core::ElectricalProduct> out;
    std::string sql = std::string("SELECT ") + kElectricalCols + kElectricalFrom + "WHERE 1=1";
    if (!include_inactive) sql += " AND p.is_active = 1";
    if (category_id > 0)   sql += " AND p.category_id = ?1";
    if (supplier_id > 0)   sql += " AND p.supplier_id = ?2";
    sql += " ORDER BY p.name";

    Stmt q(db_, sql);
    if (category_id > 0) q.bind(1, category_id);
    if (supplier_id > 0) q.bind(2, supplier_id);
    while (q.step()) out.push_back(read_electrical(q));
    return out;
}

std::optional<pos::core::ElectricalProduct> ProductRepository::find_electrical(
    std::int64_t product_id) {
    Stmt q(db_, std::string("SELECT ") + kElectricalCols + kElectricalFrom + "WHERE p.id = ?1");
    q.bind(1, product_id);
    if (!q.step()) return std::nullopt;
    return read_electrical(q);
}

// ---------------------------------------------------------------------------
// Electrical catalog writes (manager-only, atomic)
// ---------------------------------------------------------------------------
std::int64_t ProductRepository::create_electrical(
    std::int64_t actor_id, const pos::core::ElectricalProductInput& in) {
    return create_electrical(actor_id, in, 0);
}

std::int64_t ProductRepository::create_electrical(
    std::int64_t actor_id, const pos::core::ElectricalProductInput& in,
    std::int64_t opening_stock) {
    const Actor manager = require_manager(db_, actor_id, "product.create");
    validate_input(in);
    if (opening_stock < 0)
        throw ValidationError("product_repository: opening_stock must be >= 0");

    const std::string sku     = trim(in.sku);
    const std::string barcode = trim(in.barcode);

    Transaction tx(db_);
    ensure_references_exist(db_, in, /*require_active=*/true);
    ensure_sku_barcode_free(db_, in, 0);

    const std::string legacy_category = category_name(db_, in.category_id);
    const std::string brand  = trim(in.brand);
    const std::string volt   = trim(in.nominal_voltage);
    const std::string watts  = trim(in.current_or_wattage);

    Stmt ins(db_,
        "INSERT INTO products (sku, barcode, name, category, category_id, supplier_id, "
        "                      unit_type, nominal_voltage, current_or_wattage, brand, "
        "                      cost_price_cents, selling_price_cents, tax_rate_bps, "
        "                      reorder_level, is_active) "
        "VALUES (?1, NULLIF(?2,''), ?3, NULLIF(?4,''), NULLIF(?5,0), NULLIF(?6,0), "
        "        ?7, NULLIF(?8,''), NULLIF(?9,''), NULLIF(?10,''), "
        "        ?11, ?12, ?13, ?14, ?15)");
    ins.bind(1, sku);
    ins.bind(2, barcode);
    ins.bind(3, trim(in.name));
    ins.bind(4, legacy_category);
    ins.bind(5, in.category_id);
    ins.bind(6, in.supplier_id);
    ins.bind(7, in.unit_type);
    ins.bind(8, volt);
    ins.bind(9, watts);
    ins.bind(10, brand);
    ins.bind(11, in.cost_price_cents);
    ins.bind(12, in.selling_price_cents);
    ins.bind(13, in.tax_rate_bps);
    ins.bind(14, in.reorder_level);
    ins.bind(15, in.is_active ? 1 : 0);
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    if (opening_stock > 0) {
        // A new product's opening stock lands at Main (the only till location).
        Stmt bal(db_,
            "INSERT OR IGNORE INTO inventory_balances "
            "    (product_id, location_id, quantity_on_hand, updated_at) "
            "VALUES (?1, (SELECT id FROM locations WHERE name = 'Main'), ?2, "
            "        strftime('%Y-%m-%dT%H:%M:%fZ','now'))");
        bal.bind(1, id);
        bal.bind(2, opening_stock);
        bal.step();
    }

    const auto created = find_electrical(id);
    if (!created) throw std::runtime_error("product_repository: created product cannot be read");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "PRODUCT_CREATED";
    audit.entity_type = "product";
    audit.entity_id   = id;
    audit.details_json = nlohmann::json{
        {"sku", sku}, {"name", created->base.name},
        {"unit_type", created->unit_type}, {"opening_stock", opening_stock}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "product";
    sync_row.entity_id    = id;
    sync_row.operation    = "CREATE";
    sync_row.payload_json = electrical_json(*created).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

void ProductRepository::update_electrical(std::int64_t actor_id, std::int64_t product_id,
                                          const pos::core::ElectricalProductInput& in) {
    const Actor manager = require_manager(db_, actor_id, "product.update");
    validate_input(in);

    Transaction tx(db_);
    const auto before = find_electrical(product_id);
    if (!before)
        throw ValidationError("product_repository: update: unknown product id=" +
                              std::to_string(product_id));

    // Deactivating is always allowed; linking to an inactive category or
    // supplier is not, so a product is never moved into a retired bucket.
    ensure_references_exist(db_, in, /*require_active=*/in.is_active);
    ensure_sku_barcode_free(db_, in, product_id);

    const std::string legacy_category = category_name(db_, in.category_id);
    {
        Stmt upd(db_,
            "UPDATE products SET sku = ?2, barcode = NULLIF(?3,''), name = ?4, "
            "       category = NULLIF(?5,''), category_id = NULLIF(?6,0), "
            "       supplier_id = NULLIF(?7,0), unit_type = ?8, "
            "       nominal_voltage = NULLIF(?9,''), current_or_wattage = NULLIF(?10,''), "
            "       brand = NULLIF(?11,''), cost_price_cents = ?12, "
            "       selling_price_cents = ?13, tax_rate_bps = ?14, "
            "       reorder_level = ?15, is_active = ?16 "
            "WHERE id = ?1");
        upd.bind(1, product_id);
        upd.bind(2, trim(in.sku));
        upd.bind(3, trim(in.barcode));
        upd.bind(4, trim(in.name));
        upd.bind(5, legacy_category);
        upd.bind(6, in.category_id);
        upd.bind(7, in.supplier_id);
        upd.bind(8, in.unit_type);
        upd.bind(9, trim(in.nominal_voltage));
        upd.bind(10, trim(in.current_or_wattage));
        upd.bind(11, trim(in.brand));
        upd.bind(12, in.cost_price_cents);
        upd.bind(13, in.selling_price_cents);
        upd.bind(14, in.tax_rate_bps);
        upd.bind(15, in.reorder_level);
        upd.bind(16, in.is_active ? 1 : 0);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("product_repository: update affected no row");
    }

    const auto after = find_electrical(product_id);
    if (!after) throw std::runtime_error("product_repository: updated product cannot be read");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "PRODUCT_UPDATED";
    audit.entity_type = "product";
    audit.entity_id   = product_id;
    audit.details_json = nlohmann::json{
        {"sku", after->base.sku},
        {"selling_price_before", before->base.selling_price_cents},
        {"selling_price_after", after->base.selling_price_cents},
        {"is_active_before", before->base.is_active},
        {"is_active_after", after->base.is_active}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "product";
    sync_row.entity_id    = product_id;
    sync_row.operation    = "UPDATE";
    sync_row.payload_json = electrical_json(*after).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

void ProductRepository::adjust_stock(std::int64_t product_id,
                                     std::int64_t delta,
                                     const std::string& reason,
                                     const std::string& reference,
                                     std::int64_t user_id,
                                     std::int64_t location_id) {
    if (delta == 0) throw std::invalid_argument("adjust_stock: delta is zero");
    if (reason.empty()) throw std::invalid_argument("adjust_stock: empty reason");

    // Managers only, enforced here rather than by hiding the UI button.
    const Actor manager = require_manager(db_, user_id, "adjust_stock");

    Transaction tx(db_);

    {
        Stmt exists(db_, "SELECT 1 FROM products WHERE id = ?1 AND is_active = 1");
        exists.bind(1, product_id);
        if (!exists.step()) throw std::runtime_error("adjust_stock: unknown/inactive product");
    }

    // The location must exist and be active before any balance is touched.
    LocationRepository(db_).require_active(location_id, "adjust_stock");

    // Ensure a balance row exists for products created after seeding.
    {
        Stmt ins(db_,
            "INSERT OR IGNORE INTO inventory_balances "
            "    (product_id, location_id, quantity_on_hand, updated_at) "
            "VALUES (?1, ?2, 0, strftime('%Y-%m-%dT%H:%M:%fZ','now'))");
        ins.bind(1, product_id);
        ins.bind(2, location_id);
        ins.step();
    }

    std::int64_t current = 0;
    {
        Stmt q(db_,
            "SELECT quantity_on_hand FROM inventory_balances "
            "WHERE product_id = ?1 AND location_id = ?2");
        q.bind(1, product_id);
        q.bind(2, location_id);
        if (!q.step()) throw std::runtime_error("adjust_stock: missing balance row");
        current = q.col_i64(0);
    }
    if (current + delta < 0)
        throw std::runtime_error("adjust_stock: adjustment would make stock negative");

    {
        Stmt upd(db_,
            "UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand + ?2, "
            "       updated_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') "
            "WHERE product_id = ?1 AND location_id = ?3");
        upd.bind(1, product_id);
        upd.bind(2, delta);
        upd.bind(3, location_id);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("adjust_stock: balance update failed");
    }

    std::int64_t movement_id = 0;
    {
        Stmt mv(db_,
            "INSERT INTO stock_movements "
            "    (product_id, location_id, delta, reason, reference, user_id) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6)");
        mv.bind(1, product_id);
        mv.bind(2, location_id);
        mv.bind(3, delta);
        mv.bind(4, reason);
        mv.bind(5, reference);
        mv.bind(6, user_id);
        mv.step();
        movement_id = sqlite3_last_insert_rowid(db_.raw());
    }

    {
        AuditEntry audit;
        audit.user_id     = manager.id;
        audit.username    = manager.username;
        audit.action_type = "STOCK_ADJUSTED";
        audit.entity_type = "product";
        audit.entity_id   = product_id;
        audit.details_json = nlohmann::json{
            {"delta",        delta},
            {"reason",       reason},
            {"reference",    reference},
            {"balance_after", current + delta}
        }.dump();

        OutboxEntry sync_row;
        sync_row.entity_type  = "stock_movement";
        sync_row.entity_id    = movement_id;
        sync_row.operation    = "CREATE";
        sync_row.entity_key   = "stock_movement:" + std::to_string(movement_id) +
                                (reference.empty() ? "" : ":" + reference);
        sync_row.payload_json = nlohmann::json{
            {"stock_movement_id", movement_id},
            {"product_id", product_id},
            {"delta", delta},
            {"reason", reason},
            {"reference", reference},
            {"user_id", user_id}}.dump();

        write_audit_and_enqueue(db_, audit, sync_row);
    }

    tx.commit();
}

void ProductRepository::set_active(std::int64_t actor_id, std::int64_t product_id,
                                   bool active) {
    const Actor manager = require_manager(db_, actor_id, "product.set_active");

    Transaction tx(db_);
    const auto before = find_electrical(product_id);
    if (!before)
        throw ValidationError("product_repository: set_active: unknown product id=" +
                              std::to_string(product_id));
    if (before->base.is_active == active) {
        tx.rollback();
        return;   // no-op: nothing changed, nothing to record
    }

    {
        Stmt upd(db_, "UPDATE products SET is_active = ?2 WHERE id = ?1");
        upd.bind(1, product_id);
        upd.bind(2, active ? 1 : 0);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("product_repository: set_active affected no row");
    }

    const auto after = find_electrical(product_id);
    if (!after) throw std::runtime_error("product_repository: updated product cannot be read");

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = active ? "PRODUCT_ACTIVATED" : "PRODUCT_DEACTIVATED";
    audit.entity_type  = "product";
    audit.entity_id    = product_id;
    audit.details_json = nlohmann::json{
        {"sku", after->base.sku}, {"is_active", active}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "product";
    sync_row.entity_id    = product_id;
    sync_row.operation    = "UPDATE";
    sync_row.entity_key   = "product:" + std::to_string(product_id);
    sync_row.payload_json = electrical_json(*after).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

} // namespace pos::db
