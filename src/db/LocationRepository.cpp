#include "LocationRepository.h"

#include "Stmt.h"
#include "Transaction.h"

#include <stdexcept>

namespace pos::db {

std::vector<Location> LocationRepository::list(bool include_inactive) {
    std::vector<Location> out;
    Stmt q(db_, std::string("SELECT id, name, is_active FROM locations ") +
                   (include_inactive ? "" : "WHERE is_active = 1 ") + "ORDER BY name");
    while (q.step()) {
        out.push_back({q.col_i64(0), q.col_text(1), q.col_i64(2) != 0});
    }
    return out;
}

std::optional<Location> LocationRepository::find_by_id(std::int64_t id) {
    Stmt q(db_, "SELECT id, name, is_active FROM locations WHERE id = ?1");
    q.bind(1, id);
    if (!q.step()) return std::nullopt;
    return Location{q.col_i64(0), q.col_text(1), q.col_i64(2) != 0};
}

void LocationRepository::require_active(std::int64_t id, const std::string& action) {
    if (id <= 0)
        throw std::invalid_argument(action + ": a location is required");
    Stmt q(db_, "SELECT 1 FROM locations WHERE id = ?1 AND is_active = 1");
    q.bind(1, id);
    if (!q.step())
        throw std::invalid_argument(action + ": unknown or inactive location id=" +
                                    std::to_string(id));
}

std::int64_t LocationRepository::main_location_id() {
    {
        Stmt q(db_, "SELECT id FROM locations WHERE name = 'Main' LIMIT 1");
        if (q.step()) return q.col_i64(0);
    }
    // Older databases may predate the v11 seed: create it inside a transaction.
    Transaction tx(db_);
    Stmt ins(db_, "INSERT INTO locations (name) VALUES ('Main')");
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());
    tx.commit();
    return id;
}

} // namespace pos::db
