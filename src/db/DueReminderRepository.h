#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct DueReminder {
    std::int64_t id                 = 0;
    std::string  party_type;              // CUSTOMER | SUPPLIER
    std::string  party_name;
    std::int64_t supplier_id        = 0;
    std::string  reference_code;
    std::int64_t total_amount_cents = 0;
    std::int64_t balance_due_cents  = 0;
    std::string  due_date;                // YYYY-MM-DD
    std::string  status;                  // PENDING | OVERDUE | PAID
    std::string  notes;
    std::string  created_at;
};

struct DueReminderInput {
    std::string  party_type;
    std::string  party_name;
    std::int64_t supplier_id        = 0;  // required for SUPPLIER party type
    std::string  reference_code;
    std::int64_t total_amount_cents = 0;
    std::string  due_date;                // YYYY-MM-DD, required
    std::string  notes;
};

// Credit owed to us (CUSTOMER) or by us (SUPPLIER). Creating, editing and
// cancelling are manager-only. Balance is reduced by PaymentRepository
// (DUE_REMINDER reference) and the status flips to PAID at zero.
class DueReminderRepository {
public:
    explicit DueReminderRepository(DatabaseManager& db) : db_(db) {}

    std::int64_t create(std::int64_t actor_id, const DueReminderInput& in);

    // Manager correction of details. The balance can never be edited directly;
    // it is reduced by recording payments.
    void update(std::int64_t actor_id, std::int64_t reminder_id,
                const DueReminderInput& in);

    // Marks a reminder OVERDUE when it is PENDING and passed its due date.
    // Idempotent; returns the number of rows transitioned.
    int mark_overdue(std::int64_t actor_id, const std::string& as_of_date);

    // Open reminders: PENDING or OVERDUE, oldest due date first.
    std::vector<DueReminder> open(const std::string& as_of_date, int limit = 200);
    std::vector<DueReminder> list(bool include_paid, int limit = 500);
    std::optional<DueReminder> find_by_id(std::int64_t id);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
