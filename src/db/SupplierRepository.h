#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct Supplier {
    std::int64_t id                 = 0;
    std::string  name;
    std::string  phone;
    std::string  contact_person;
    std::int64_t payment_terms_days = 0;
    std::int64_t balance_due_cents  = 0;   // read-only here; payments write it
    std::string  notes;
    bool         is_active          = true;
    std::int64_t product_count      = 0;   // populated by list() for the UI
};

// Contact details are editable here; balance_due_cents belongs to the payment
// stage and is never writable from this repository.
struct SupplierInput {
    std::string  name;
    std::string  phone;
    std::string  contact_person;
    std::int64_t payment_terms_days = 0;
    std::string  notes;
};

class SupplierRepository {
public:
    explicit SupplierRepository(DatabaseManager& db) : db_(db) {}

    std::vector<Supplier> list(bool include_inactive = true);
    std::optional<Supplier> find_by_id(std::int64_t id);
    std::optional<Supplier> find_by_name(const std::string& name);

    // Manager-only writes, each atomic with its audit_logs and sync_queue rows.
    std::int64_t create(std::int64_t actor_id, const SupplierInput& in);
    void update(std::int64_t actor_id, std::int64_t supplier_id, const SupplierInput& in);
    void set_active(std::int64_t actor_id, std::int64_t supplier_id, bool active);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
