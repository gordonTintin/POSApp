#pragma once

#include "core/Product.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pos::core {

// Unit types accepted by the schema (products.unit_type CHECK constraint).
// Quantities are always whole units, so METER/ROLL sales are whole-unit too.
inline constexpr const char* kUnitTypes[] = {"PCS", "METER", "ROLL", "PACK", "SET"};
inline constexpr int kUnitTypeCount = 5;

bool is_valid_unit_type(const std::string& unit_type);

// Electrical catalog record: the product row plus the electrical metadata
// added in migration v2. Prices remain the canonical integer *_cents columns.
struct ElectricalProduct {
    Product      base;
    std::int64_t category_id        = 0;   // 0 = unlinked
    std::int64_t supplier_id        = 0;   // 0 = no supplier
    std::string  category_name;            // resolved for display
    std::string  supplier_name;            // resolved for display
    std::string  unit_type          = "PCS";
    std::string  nominal_voltage;          // e.g. "230V", "12V DC"
    std::string  current_or_wattage;       // e.g. "10A", "60W"
    std::string  brand;
    std::int64_t quantity_on_hand   = 0;
};

// Validated input for create/update. Empty optional strings are stored as NULL.
struct ElectricalProductInput {
    std::string  sku;
    std::string  barcode;
    std::string  name;
    std::int64_t category_id        = 0;
    std::int64_t supplier_id        = 0;
    std::string  unit_type          = "PCS";
    std::string  nominal_voltage;
    std::string  current_or_wattage;
    std::string  brand;
    std::int64_t cost_price_cents    = 0;
    std::int64_t selling_price_cents = 0;
    std::int64_t tax_rate_bps        = 0;   // basis points
    std::int64_t reorder_level       = 0;   // whole units
    bool         is_active           = true;
};

} // namespace pos::core
