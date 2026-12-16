#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct Category {
    std::int64_t id   = 0;
    std::string  name;
    std::string  description;
    bool         is_active = true;
    std::int64_t product_count = 0;   // populated by list() for the UI
};

class CategoryRepository {
public:
    explicit CategoryRepository(DatabaseManager& db) : db_(db) {}

    // Reads (no authorization: the catalog is visible to every cashier).
    std::vector<Category> list(bool include_inactive = true);
    std::optional<Category> find_by_id(std::int64_t id);
    std::optional<Category> find_by_name(const std::string& name);

    // Manager-only writes. Each runs in its own BEGIN IMMEDIATE transaction and
    // writes its audit_logs row and traceable sync_queue row atomically.
    // Validation (empty or duplicate name, negative terms) happens before the
    // transaction is opened; unknown ids throw std::invalid_argument and bad
    // actors throw PermissionDenied.
    std::int64_t create(std::int64_t actor_id,
                        const std::string& name,
                        const std::string& description);

    // Renaming keeps products.category (the legacy display text) in sync, so
    // existing receipts, reports and the product list never show a stale name.
    void update(std::int64_t actor_id,
                std::int64_t category_id,
                const std::string& name,
                const std::string& description);

    void set_active(std::int64_t actor_id, std::int64_t category_id, bool active);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
