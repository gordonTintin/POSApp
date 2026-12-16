#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct Location {
    std::int64_t id        = 0;
    std::string  name;
    bool         is_active = true;
};

// Stock locations. This arc runs one till at 'Main'; the table exists so stock
// transfers and a future second location have a real foreign key to point at.
class LocationRepository {
public:
    explicit LocationRepository(DatabaseManager& db) : db_(db) {}

    std::vector<Location> list(bool include_inactive = false);
    std::optional<Location> find_by_id(std::int64_t id);

    // The id of the seeded 'Main' location. Created on first use if the database
    // predates the seed, so callers never have to branch on a missing row.
    std::int64_t main_location_id();

    // Throws std::invalid_argument when `id` is not a known, active location.
    // Repositories call this before writing stock so an unknown or retired
    // location can never receive a balance or a movement.
    void require_active(std::int64_t id, const std::string& action);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
