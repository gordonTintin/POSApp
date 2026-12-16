#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

// A customer credit account. `credit_limit_cents` is integer minor units and
// 0 means "no credit allowed": every charge to such a customer is refused.
struct Customer {
    std::int64_t id                 = 0;
    std::string  name;
    std::string  phone;
    std::string  notes;
    std::int64_t credit_limit_cents = 0;   // 0 = no credit allowed
    bool         is_active          = true;
    std::string  created_at;
    std::int64_t balance_cents      = 0;   // derived: SUM(customer_ledger.amount_cents)
};

struct CustomerInput {
    std::string  name;
    std::string  phone;
    std::string  notes;
    std::int64_t credit_limit_cents = 0;
};

// One customer_ledger row. A CHARGE is positive (the customer owes more); a
// PAYMENT is negative. The balance is always SUM(amount_cents), never a cached
// column, so the ledger and the balance cannot disagree.
struct CustomerLedgerRow {
    std::int64_t id           = 0;
    std::int64_t customer_id  = 0;
    std::int64_t sale_id      = 0;   // 0 when not tied to a sale
    std::int64_t amount_cents = 0;
    std::string  kind;               // CHARGE | PAYMENT
    std::int64_t user_id      = 0;
    std::string  username;
    std::string  created_at;
    std::int64_t reversed_cents = 0;   // PAYMENT rows: reversed by CUSTOMER_PAYMENT rows
};

// Append-only customer credit. Nothing is ever deleted. A charge is offset by a
// paying entry (a void writes the matching PAYMENT row); a payment is offset by
// a shared `reversals` row (entity_type = 'CUSTOMER_PAYMENT') which also removes
// the linked inbound `payments` row's cash from the day totals.
class CustomerRepository {
public:
    explicit CustomerRepository(DatabaseManager& db) : db_(db) {}

    std::vector<Customer> list(bool include_inactive = true);
    std::optional<Customer> find_by_id(std::int64_t id);

    // Manager-only, audited, synced.
    std::int64_t create(std::int64_t actor_id, const CustomerInput& in);
    void update(std::int64_t actor_id, std::int64_t customer_id, const CustomerInput& in);

    // Records a credit payment (reduces the balance). Writes, in one transaction:
    // a customer_ledger PAYMENT row, an inbound `payments` row linked to it via
    // payments.customer_payment_id (the money really was received), the audit row
    // and both sync rows. Returns the customer_ledger row id, which is the
    // entity_id a CUSTOMER_PAYMENT reversal points at.
    std::int64_t record_payment(std::int64_t actor_id, std::int64_t customer_id,
                                std::int64_t amount_cents, const std::string& method,
                                const std::string& external_ref);

    // Reverses (part of) a customer payment: a shared reversals row of type
    // CUSTOMER_PAYMENT plus the compensating customer_ledger entry, together in
    // one transaction. The linked payments row's cash effect is netted out by
    // ReversalRepository::day_receipts withholding reversed CUSTOMER_PAYMENT rows.
    std::int64_t reverse_payment(std::int64_t actor_id, std::int64_t ledger_payment_id,
                                 std::int64_t amount_cents, const std::string& reason);

    std::vector<CustomerLedgerRow> ledger(std::int64_t customer_id, int limit = 500);
    std::int64_t balance_of(std::int64_t customer_id);

    // Migration helper (called from the v10 step inside its transaction).
    static void apply_credit_schema(DatabaseManager& db);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
