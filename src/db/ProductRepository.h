#pragma once

#include "DatabaseManager.h"
#include "core/ElectricalProduct.h"
#include "core/Product.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct ProductStock {
    pos::core::Product product;
    std::int64_t       quantity_on_hand = 0;
    // Electrical metadata (migration v2). `product.category` is the legacy
    // display text and is kept equal to `category_name` by the repository.
    std::string  category_name;      // "" when unlinked
    std::string  supplier_name;      // "" when no supplier
    std::string  unit_type = "PCS";
    std::string  nominal_voltage;
    std::string  current_or_wattage;
    std::string  brand;
    std::int64_t category_id = 0;
    std::int64_t supplier_id = 0;
};

class ProductRepository {
public:
    explicit ProductRepository(DatabaseManager& db) : db_(db) {}

    // Checkout lookups: active products only.
    std::optional<pos::core::Product> find_by_barcode(const std::string& barcode);
    std::optional<pos::core::Product> find_by_sku(const std::string& sku);

    // Case-insensitive-ish LIKE search over sku / name / barcode (SQLite LIKE
    // is case-insensitive for ASCII by default).
    std::vector<pos::core::Product> search(const std::string& query, int limit = 20);

    // Stock is per location. Callers pass the location explicitly (no default):
    // this arc runs a single till at 'Main', resolved once by
    // App::main_location_id().
    std::vector<ProductStock> list_with_stock(std::int64_t location_id);
    std::int64_t stock_for(std::int64_t product_id, std::int64_t location_id);

    // --- electrical catalog reads (any authenticated user) ------------------
    std::vector<pos::core::ElectricalProduct> list_electrical(bool include_inactive,
                                                              std::int64_t category_id = 0,
                                                              std::int64_t supplier_id = 0);
    std::optional<pos::core::ElectricalProduct> find_electrical(std::int64_t product_id);

    // --- manager-only writes -------------------------------------------------
    // Each call runs in one BEGIN IMMEDIATE transaction and writes the product
    // change, one audit_logs row and its linked sync_queue row atomically.
    // Input is validated first (unit type, non-negative *_cents, reorder level,
    // unique SKU/barcode, existing category/supplier references).
    std::int64_t create_electrical(std::int64_t actor_id,
                                   const pos::core::ElectricalProductInput& in);

    // New products with no existing stock row start at `opening_stock` units.
    std::int64_t create_electrical(std::int64_t actor_id,
                                   const pos::core::ElectricalProductInput& in,
                                   std::int64_t opening_stock);

    void update_electrical(std::int64_t actor_id,
                           std::int64_t product_id,
                           const pos::core::ElectricalProductInput& in);

    // Atomic stock adjustment: balance update + stock_movements row + outbox
    // row keyed by the real movement id, all in one BEGIN IMMEDIATE
    // transaction. Rejects any delta that would drive stock negative.
    void adjust_stock(std::int64_t product_id,
                      std::int64_t delta,
                      const std::string& reason,
                      const std::string& reference,
                      std::int64_t user_id,
                      std::int64_t location_id);

    // Manager-only activate/deactivate (audited + synced like the other
    // category/supplier toggles). Deactivating keeps history and stock intact;
    // the product simply stops appearing in checkout lookups and the catalog.
    void set_active(std::int64_t actor_id, std::int64_t product_id, bool active);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
