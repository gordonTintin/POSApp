#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct Expense {
    std::int64_t id           = 0;
    std::string  category;
    std::string  title;
    std::int64_t amount_cents = 0;   // always > 0
    std::string  method;             // CASH | MOBILE_MONEY | CARD | BANK_TRANSFER
    std::string  payee;
    std::string  notes;
    std::string  expense_date;       // YYYY-MM-DD
    std::int64_t created_by   = 0;
    std::string  created_by_username;
    std::string  created_at;
};

struct ExpenseInput {
    std::string  category;
    std::string  title;
    std::int64_t amount_cents = 0;
    std::string  method;
    std::string  payee;
    std::string  notes;
    std::string  expense_date;       // defaults to today (UTC) when empty
};

struct ExpenseTotal {
    std::string  category;
    std::int64_t count       = 0;
    std::int64_t total_cents = 0;
};

// Operating expenses. Recording is manager-only (it moves money out of the
// till) and each write is audited and enqueued for sync.
// 19b-2 (schema v18): a reversal of an expense. The expense row is never
// changed; this row records how much was reversed, why, by whom and when.
struct ExpenseReversal {
    std::int64_t id              = 0;
    std::int64_t expense_id      = 0;
    std::int64_t amount_cents    = 0;
    std::string  reason;
    std::int64_t reversed_by_id  = 0;
    std::string  reversed_by_username;
    std::string  created_at;
};

class ExpenseRepository {
public:
    explicit ExpenseRepository(DatabaseManager& db) : db_(db) {}

    std::int64_t record(std::int64_t actor_id, const ExpenseInput& in);

    // 19b-2: reverse up to `amount_cents` of an expense (a typo correction is a
    // reversal plus a new expense). Rejects an empty reason, a non-positive
    // amount, an unknown expense, and anything past amount - already_reversed
    // (read inside the transaction). Audit EXPENSE_REVERSED; outbox UPDATE.
    std::int64_t reverse_expense(std::int64_t expense_id, std::int64_t amount_cents,
                                 const std::string& reason, std::int64_t user_id);

    // Reversals recorded against one expense, oldest first.
    std::vector<ExpenseReversal> reversals_for(std::int64_t expense_id);
    // Sum of reversals for one expense.
    std::int64_t reversed_cents(std::int64_t expense_id);

    std::vector<Expense> list(const std::string& from_date, const std::string& to_date,
                              int limit = 500);
    std::vector<ExpenseTotal> totals_by_category(const std::string& from_date,
                                                 const std::string& to_date);
    std::int64_t total_cents(const std::string& from_date, const std::string& to_date);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
