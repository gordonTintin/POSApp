#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pos::db {

// The three things that can be reversed. One shared table serves all of them.
namespace reversal {
inline constexpr const char* kPayment           = "PAYMENT";
inline constexpr const char* kCustomerPayment   = "CUSTOMER_PAYMENT";
inline constexpr const char* kSupplierBillPayment = "SUPPLIER_BILL_PAYMENT";
} // namespace reversal

struct Reversal {
    std::int64_t id             = 0;
    std::string  entity_type;
    std::int64_t entity_id      = 0;
    std::int64_t amount_cents   = 0;
    std::string  reason;
    std::int64_t reversed_by_id = 0;
    std::string  reversed_by_username;
    std::string  created_at;
};

// Append-only reversal ledger. The original payment is never modified or
// deleted; a reversal row records how much of it was reversed, why, by whom
// and when. Every write is manager-only and commits together with its audit
// row and a sync_queue row (entity_type = 'reversal').
class ReversalRepository {
public:
    explicit ReversalRepository(DatabaseManager& db) : db_(db) {}

    // Reverses up to `amount_cents` of (entity_type, entity_id). Rejects:
    //   * an unknown entity type,
    //   * an empty/blank reason (also enforced by the schema),
    //   * a non-positive amount,
    //   * a payment or bill that does not exist,
    //   * amount_cents that would push the reversed total above the original
    //     (the cap is original - already_reversed, read inside this transaction).
    std::int64_t reverse(std::int64_t actor_id, const std::string& entity_type,
                         std::int64_t entity_id, std::int64_t amount_cents,
                         const std::string& reason);

    std::vector<Reversal> list_for(const std::string& entity_type,
                                   std::int64_t entity_id) const;
    std::int64_t reversed_total(const std::string& entity_type,
                                std::int64_t entity_id) const;

    // Reversals created on a UTC day, newest first (Dashboard / Payments).
    std::vector<Reversal> list_by_date(const std::string& date_yyyy_mm_dd) const;
    std::int64_t reversed_total_by_date(const std::string& entity_type,
                                        const std::string& date_yyyy_mm_dd) const;

    // Reversed amounts of CUSTOMER_PAYMENT cash items for a UTC day: the linked
    // `payments` rows are found through payments.customer_payment_id, and the
    // reversal rows of type CUSTOMER_PAYMENT are summed. day_receipts() nets
    // this out of the cash figure so a reversed account payment stops counting.
    std::int64_t reversed_customer_cash_by_payment_date(
        const std::string& date_yyyy_mm_dd) const;

    // Stage 19c: the same two sums over an inclusive date range, for the range
    // report. The single-day functions above delegate here with from == to, so
    // the range and the day cannot disagree.
    std::int64_t reversed_total_in_range(const std::string& entity_type,
                                         const std::string& from_yyyy_mm_dd,
                                         const std::string& to_yyyy_mm_dd) const;
    std::int64_t reversed_customer_cash_by_payment_date_in_range(
        const std::string& from_yyyy_mm_dd, const std::string& to_yyyy_mm_dd) const;

private:
    DatabaseManager& db_;
    // Stage 20: the business timezone for the range reversal sums.
    std::string business_zone() const;
};

} // namespace pos::db
