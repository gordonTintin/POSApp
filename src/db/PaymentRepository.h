#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

inline constexpr const char* kPaymentDirections[] = {
    "INBOUND_CUSTOMER", "OUTBOUND_SUPPLIER"};
inline constexpr const char* kPaymentMethods[] = {
    "CASH", "MOBILE_MONEY", "CARD", "BANK_TRANSFER"};

struct Payment {
    std::int64_t id           = 0;
    std::string  direction;          // INBOUND_CUSTOMER | OUTBOUND_SUPPLIER
    std::string  reference_type;     // SALE | SUPPLIER_BILL | DUE_REMINDER
    std::int64_t reference_id = 0;   // 0 = unlinked
    std::int64_t amount_cents = 0;   // always > 0
    std::string  method;             // CASH | MOBILE_MONEY | CARD | BANK_TRANSFER
    std::string  external_ref;
    std::string  paid_at;
    std::int64_t recorded_by  = 0;
    std::string  recorded_by_username;
    std::string  created_at;
};

struct PaymentInput {
    std::string  direction;
    std::string  reference_type;
    std::int64_t reference_id = 0;
    std::int64_t amount_cents = 0;
    std::string  method;
    std::string  external_ref;
    // Defaults to now (UTC) when empty.
    std::string  paid_at;
};

// Money taken in (INBOUND_CUSTOMER) or paid out (OUTBOUND_SUPPLIER).
//
// Side effects, all inside the recording transaction:
//   OUTBOUND_SUPPLIER: suppliers.balance_due_cents -= amount (same supplier,
//     when reference_type = SUPPLIER_BILL)
//   DUE_REMINDER:      due_reminders.balance_due_cents -= amount, status
//     becomes PAID when the balance reaches zero
//
// Amounts are integer cents, always positive. The direction must match the
// reference (a sale cannot be paid outbound to a supplier, etc.).
class PaymentRepository {
public:
    explicit PaymentRepository(DatabaseManager& db) : db_(db) {}

    // Any authenticated user can record a collection; paying a supplier is a
    // privileged financial operation and requires a Manager.
    std::int64_t record(std::int64_t actor_id, const PaymentInput& in);

    std::vector<Payment> list(const std::string& date_yyyy_mm_dd, int limit = 200);

    // Stage 19c-3: an inclusive range with an optional method filter. The range
    // is the same `paid_at >= from AND < to + 1 day` predicate the single-day
    // list uses (a day is from == to); an empty `method` matches every method.
    std::vector<Payment> list_range(const std::string& from_yyyy_mm_dd,
                                    const std::string& to_yyyy_mm_dd,
                                    const std::string& method = {}, int limit = 500);
    std::optional<Payment> find_by_id(std::int64_t id);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
