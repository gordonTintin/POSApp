#include "TransferRepository.h"

#include "Authz.h"
#include "LocationRepository.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

struct ValidationError : std::invalid_argument {
    explicit ValidationError(const std::string& what) : std::invalid_argument(what) {}
};

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

constexpr const char* kTransferCols =
    "t.id, t.reference, t.from_location, t.to_location, "
    "COALESCE(f.name,''), COALESCE(l.name,''), t.user_id, COALESCE(u.username,''), "
    "t.created_at, "
    "(SELECT COALESCE(SUM(x.quantity),0) FROM stock_transfer_lines x WHERE x.transfer_id = t.id)";

constexpr const char* kTransferFrom =
    "FROM stock_transfers t "
    "LEFT JOIN locations f ON f.id = t.from_location "
    "LEFT JOIN locations l ON l.id = t.to_location "
    "LEFT JOIN users u ON u.id = t.user_id ";

StockTransfer read_transfer(Stmt& q) {
    StockTransfer t;
    t.id            = q.col_i64(0);
    t.reference     = q.col_text(1);
    t.from_location = q.col_i64(2);
    t.to_location   = q.col_i64(3);
    t.from_name     = q.col_text(4);
    t.to_name       = q.col_text(5);
    t.user_id       = q.col_i64(6);
    t.username      = q.col_text(7);
    t.created_at    = q.col_text(8);
    t.units         = q.col_i64(9);
    return t;
}

} // namespace

std::int64_t TransferRepository::create_transfer(std::int64_t actor_id,
                                                 std::int64_t from_location,
                                                 std::int64_t to_location,
                                                 const std::vector<TransferLine>& lines,
                                                 const std::string& reference) {
    const Actor manager = require_manager(db_, actor_id, "transfer.create_transfer");
    if (from_location == to_location)
        throw ValidationError("transfer: from and to locations must differ");
    if (lines.empty())
        throw ValidationError("transfer: at least one line is required");

    LocationRepository locations(db_);
    locations.require_active(from_location, "transfer");
    locations.require_active(to_location, "transfer");

    Transaction tx(db_);

    // Check every line before writing anything: an over-transfer must leave the
    // ledger untouched, not half-moved.
    Stmt bal(db_,
        "SELECT quantity_on_hand FROM inventory_balances "
        "WHERE product_id = ?1 AND location_id = ?2");
    for (const auto& line : lines) {
        if (line.quantity <= 0)
            throw ValidationError("transfer: quantities must be positive whole units");
        bal.reset();
        bal.bind(1, line.product_id);
        bal.bind(2, from_location);
        const std::int64_t available = bal.step() ? bal.col_i64(0) : 0;
        if (line.quantity > available)
            throw ValidationError(
                "transfer: over-transfer rejected (product " + std::to_string(line.product_id) +
                " has " + std::to_string(available) + " at the source, tried " +
                std::to_string(line.quantity) + ")");
    }

    const std::string ref = trim(reference);
    // No reference supplied: use TR-<user>-<unix epoch ms>. The UNIQUE constraint
    // stays (a duplicate is a real error), but the fallback is unique in
    // practice, so two unreferenced transfers by the same user no longer collide.
    std::string generated;
    if (ref.empty()) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
        generated = "TR-" + std::to_string(manager.id) + "-" + std::to_string(ms);
    }
    const std::string& final_ref = ref.empty() ? generated : ref;
    Stmt ins_transfer(db_,
        "INSERT INTO stock_transfers (reference, from_location, to_location, user_id) "
        "VALUES (?1, ?2, ?3, ?4)");
    ins_transfer.bind(1, final_ref);
    ins_transfer.bind(2, from_location);
    ins_transfer.bind(3, to_location);
    ins_transfer.bind(4, manager.id);
    ins_transfer.step();
    const std::int64_t transfer_id = sqlite3_last_insert_rowid(db_.raw());

    Stmt ins_line(db_,
        "INSERT INTO stock_transfer_lines (transfer_id, product_id, quantity) VALUES (?1, ?2, ?3)");
    Stmt mv(db_,
        "INSERT INTO stock_movements (product_id, location_id, delta, reason, reference, user_id) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6)");
    Stmt upd(db_,
        "UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand + ?3, "
        "       updated_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') "
        "WHERE product_id = ?1 AND location_id = ?2");

    for (const auto& line : lines) {
        ins_line.reset();
        ins_line.bind(1, transfer_id);
        ins_line.bind(2, line.product_id);
        ins_line.bind(3, line.quantity);
        ins_line.step();

        // TRANSFER_OUT: negative at the source, keyed to the transfer id.
        mv.reset();
        mv.bind(1, line.product_id);
        mv.bind(2, from_location);
        mv.bind(3, -line.quantity);
        mv.bind(4, std::string("TRANSFER_OUT"));
        mv.bind(5, std::to_string(transfer_id));
        mv.bind(6, manager.id);
        mv.step();

        // TRANSFER_IN: positive at the destination, same key.
        mv.reset();
        mv.bind(1, line.product_id);
        mv.bind(2, to_location);
        mv.bind(3, line.quantity);
        mv.bind(4, std::string("TRANSFER_IN"));
        mv.bind(5, std::to_string(transfer_id));
        mv.bind(6, manager.id);
        mv.step();

        // Source down.
        upd.reset();
        upd.bind(1, line.product_id);
        upd.bind(2, from_location);
        upd.bind(3, -line.quantity);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("transfer: source balance update failed");

        // Destination up; create the row first if the product has none there yet.
        Stmt mk(db_,
            "INSERT OR IGNORE INTO inventory_balances (product_id, location_id, quantity_on_hand) "
            "VALUES (?1, ?2, 0)");
        mk.bind(1, line.product_id);
        mk.bind(2, to_location);
        mk.step();

        upd.reset();
        upd.bind(1, line.product_id);
        upd.bind(2, to_location);
        upd.bind(3, line.quantity);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("transfer: destination balance update failed");
    }

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "STOCK_TRANSFERRED";
    audit.entity_type  = "stock_transfer";
    audit.entity_id    = transfer_id;
    audit.details_json = nlohmann::json{
        {"transfer_id", transfer_id}, {"reference", final_ref},
        {"from_location", from_location}, {"to_location", to_location},
        {"line_count", static_cast<std::int64_t>(lines.size())}}.dump();

    OutboxEntry out;
    out.entity_type  = "stock_transfer";
    out.entity_id    = transfer_id;
    out.operation    = "CREATE";
    out.entity_key   = "stock_transfer:" + std::to_string(transfer_id);
    out.payload_json = nlohmann::json{
        {"transfer_id", transfer_id}, {"reference", final_ref},
        {"from_location", from_location}, {"to_location", to_location},
        {"user_id", manager.id}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
    return transfer_id;
}

std::vector<StockTransfer> TransferRepository::list(int limit) {
    std::vector<StockTransfer> out;
    if (limit <= 0) limit = 200;
    Stmt q(db_, std::string("SELECT ") + kTransferCols + kTransferFrom +
                   "ORDER BY t.id DESC LIMIT ?1");
    q.bind(1, limit);
    while (q.step()) out.push_back(read_transfer(q));
    return out;
}

std::optional<StockTransfer> TransferRepository::find_by_id(std::int64_t id) {
    Stmt q(db_, std::string("SELECT ") + kTransferCols + kTransferFrom + "WHERE t.id = ?1");
    q.bind(1, id);
    if (!q.step()) return std::nullopt;
    return read_transfer(q);
}

std::int64_t TransferRepository::total_stock(std::int64_t product_id) {
    Stmt q(db_,
        "SELECT COALESCE(SUM(quantity_on_hand), 0) FROM inventory_balances "
        "WHERE product_id = ?1");
    q.bind(1, product_id);
    return q.step() ? q.col_i64(0) : 0;
}

} // namespace pos::db
