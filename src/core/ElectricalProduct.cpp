#include "ElectricalProduct.h"

#include <algorithm>
#include <cctype>

namespace pos::core {

bool is_valid_unit_type(const std::string& unit_type) {
    return std::find_if(std::begin(kUnitTypes), std::end(kUnitTypes),
                        [&](const char* u) { return unit_type == u; }) != std::end(kUnitTypes);
}

} // namespace pos::core
