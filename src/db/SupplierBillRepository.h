#pragma once

#include "DatabaseManager.h"
#include "ReversalRepository.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct SupplierBillInput {
    std::int64_t supplier_id        = 0;
    std::string  reference;
    std::string  bill_date;          // YYYY-MM-DD
    std::string  due_date;           // YYYY-MM-DD, optional
    std::int64_t total_amount_cents = 0;
    std::string  notes;
};

struct SupplierBillPayment {
    std::int64_t id           = 0;
    std::int64_t bill_id      = 0;
    std::int64_t amount_cents = 0;
    std::string  method;
    std::string  external_ref;
    std::string  paid_at;
    std::int64_t recorded_by  = 0;
    std::string  username;
    std::int64_t reversed_cents = 0;   // sum of SUPPLIER_BILL_PAYMENT reversals
};

struct SupplierBill {
    std::int64_t id                 = 0;
    std::int64_t supplier_id        = 0;
    std::string  supplier_name;
    std::string  reference;
    std::string  bill_date;
    std::string  due_date;
    std::int64_t total_amount_cents = 0;
    std::int64_t balance_due_cents  = 0;
    std::string  status;              // OPEN | PAID | CANCELLED
    std::string  notes;
    std::string  created_at;
    std::int64_t payments            = 0;   // count of payments still in effect
    std::vector<SupplierBillPayment> payment_rows;
};

// Supplier bills: what the shop owes a supplier.
//
// Money movements, all integer minor units and all in one transaction with the
// audit and outbox rows:
//   create:  suppliers.balance_due_cents += total
//   pay:     a supplier_bill_payments row, suppliers balance -= payment, bill
//            balance -= payment (PAID at zero). Cash out: it never touches
//            day_receipts.
//   reverse: a shared `reversals` row (SUPPLIER_BILL_PAYMENT) plus a compensating
//            effect: suppliers balance += reversed part, bill balance += it.
// Nothing is deleted; a bill or payment row is never removed.
class SupplierBillRepository {
public:
    explicit SupplierBillRepository(DatabaseManager& db) : db_(db) {}

    std::int64_t create(std::int64_t actor_id, const SupplierBillInput& in);
    void pay(std::int64_t actor_id, std::int64_t bill_id, std::int64_t amount_cents,
             const std::string& method, const std::string& external_ref);
    std::int64_t reverse_payment(std::int64_t actor_id, std::int64_t payment_id,
                                 std::int64_t amount_cents, const std::string& reason);

    std::vector<SupplierBill> list(bool include_cancelled = false, int limit = 200);
    std::optional<SupplierBill> find_by_id(std::int64_t bill_id);

    // Stage 19c-3: a supplier's payment history over an optional inclusive range
    // (empty from/to = all dates), oldest first. Each payment carries its
    // amount, the reversed part and who recorded it; the reversal reasons are
    // read from the shared `reversals` table (SUPPLIER_BILL_PAYMENT), so a
    // reversal is visible with its reason without a schema change.
    struct SupplierPaymentHistoryRow {
        SupplierBillPayment payment;
        std::int64_t        bill_id       = 0;
        std::string         bill_reference;
        std::vector<Reversal> reversals;   // reason / who / when, oldest first
    };
    std::vector<SupplierPaymentHistoryRow> payment_history(std::int64_t supplier_id,
                                                           const std::string& from = {},
                                                           const std::string& to = {});

private:
    DatabaseManager& db_;
};

} // namespace pos::db
