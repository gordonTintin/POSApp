#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct TransferLine {
    std::int64_t product_id = 0;
    std::int64_t quantity   = 0;   // whole units, > 0
};

struct StockTransfer {
    std::int64_t id            = 0;
    std::string  reference;
    std::int64_t from_location = 0;
    std::int64_t to_location   = 0;
    std::string  from_name;
    std::string  to_name;
    std::int64_t user_id       = 0;
    std::string  username;
    std::string  created_at;
    std::int64_t units         = 0;   // sum of the lines
};

// Moves whole units between two locations as a paired TRANSFER_OUT /
// TRANSFER_IN stock movement with the same transfer id, all in one transaction.
//
// Valuation is global: both movements are valued at the existing
// products.cost_price_cents, so a transfer can never change total inventory
// value (see ReportsRepository::stock_valuation). Per-location cost is a TODO.
class TransferRepository {
public:
    explicit TransferRepository(DatabaseManager& db) : db_(db) {}

    // Manager-only. Rejects:
    //   * from == to (the CHECK also enforces it),
    //   * an unknown or inactive location,
    //   * a non-positive or missing line quantity,
    //   * a line with no balance row at `from`, or quantity > that balance
    //     (over-transfer), which is checked before anything is written.
    // Returns the transfer id.
    std::int64_t create_transfer(std::int64_t actor_id, std::int64_t from_location,
                                 std::int64_t to_location,
                                 const std::vector<TransferLine>& lines,
                                 const std::string& reference);

    std::vector<StockTransfer> list(int limit = 200);
    std::optional<StockTransfer> find_by_id(std::int64_t id);

    // True total balance of one product across every location (the whole shop).
    std::int64_t total_stock(std::int64_t product_id);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
