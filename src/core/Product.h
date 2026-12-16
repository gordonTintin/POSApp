#pragma once

#include <cstdint>
#include <string>

namespace pos::core {

// Legacy catalog view (sku/barcode/name/category text + prices). Category and
// supplier links, electrical specs and the unit type live in
// pos::db::ElectricalProduct so that existing sales/checkout code keeps its
// lightweight type. Prices are integer cents (canonical *_cents columns).
struct Product {
    std::int64_t id = 0;
    std::string  sku;
    std::string  barcode;
    std::string  name;
    std::string  category;
    std::int64_t cost_price_cents    = 0;
    std::int64_t selling_price_cents = 0;
    std::int64_t tax_rate_bps        = 0;
    std::int64_t reorder_level       = 0;
    bool         is_active           = true;
};

} // namespace pos::core
