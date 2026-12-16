#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

// One ordered line. `quantity` is whole units; `unit_cost_cents` is integer
// minor units, so the line total is quantity * unit_cost_cents exactly.
struct PurchaseOrderLineInput {
    std::int64_t product_id      = 0;
    std::int64_t quantity        = 0;
    std::int64_t unit_cost_cents = 0;
};

struct PurchaseOrderLine {
    std::int64_t id              = 0;
    std::int64_t product_id      = 0;
    std::string  sku;
    std::string  name;
    std::int64_t quantity        = 0;
    std::int64_t unit_cost_cents = 0;
    std::int64_t line_total_cents = 0;
    std::int64_t received_units  = 0;   // sum of PO_RECEIVE movements for this line
};

struct PurchaseOrder {
    std::int64_t id          = 0;
    std::string  reference;
    std::int64_t supplier_id = 0;
    std::string  supplier_name;
    std::string  status;            // DRAFT | SENT | RECEIVED | CANCELLED
    std::int64_t total_cents = 0;
    std::string  notes;
    std::string  created_by_username;
    std::string  created_at;
    std::string  received_at;
    std::int64_t units       = 0;
    std::vector<PurchaseOrderLine> lines;
};

// Purchase orders: DRAFT -> SENT -> RECEIVED, or DRAFT/SENT -> CANCELLED.
//
// Receiving writes PO_RECEIVE stock movements at Main, in one transaction with
// the status change, audit and outbox rows. It deliberately does NOT create a
// supplier bill and does NOT touch suppliers.balance_due_cents (a bill is
// created by hand on the Supplier Bills page).
class PurchaseOrderRepository {
public:
    explicit PurchaseOrderRepository(DatabaseManager& db) : db_(db) {}

    // Manager-only. Validates: known supplier, at least one line, positive whole
    // units, non-negative unit cost, known products. Returns the PO id.
    std::int64_t create(std::int64_t actor_id, std::int64_t supplier_id,
                        const std::vector<PurchaseOrderLineInput>& lines,
                        const std::string& reference);

    // DRAFT -> SENT. Rejects any other starting status.
    void send(std::int64_t actor_id, std::int64_t po_id);

    // SENT -> RECEIVED, writing one PO_RECEIVE movement per line at Main.
    // Rejects a non-SENT order and any line whose received quantity would
    // exceed what was ordered.
    void receive(std::int64_t actor_id, std::int64_t po_id, std::int64_t location_id);

    // DRAFT or SENT -> CANCELLED. A RECEIVED order cannot be cancelled.
    void cancel(std::int64_t actor_id, std::int64_t po_id);

    std::vector<PurchaseOrder> list(int limit = 200);
    std::optional<PurchaseOrder> find_by_id(std::int64_t po_id);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
