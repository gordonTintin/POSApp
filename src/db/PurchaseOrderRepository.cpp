#include "PurchaseOrderRepository.h"

#include "Authz.h"
#include "LocationRepository.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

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

constexpr const char* kPoCols =
    "p.id, p.reference, p.supplier_id, COALESCE(s.name,''), p.status, p.total_cents, "
    "COALESCE(p.notes,''), COALESCE(c.username,''), p.created_at, "
    "COALESCE(p.received_at,''), "
    "(SELECT COALESCE(SUM(l.quantity),0) FROM purchase_order_lines l "
    " WHERE l.purchase_order_id = p.id)";

constexpr const char* kPoFrom =
    "FROM purchase_orders p "
    "LEFT JOIN suppliers s ON s.id = p.supplier_id "
    "LEFT JOIN users c ON c.id = p.created_by ";

PurchaseOrder read_po(Stmt& q) {
    PurchaseOrder p;
    p.id                 = q.col_i64(0);
    p.reference          = q.col_text(1);
    p.supplier_id        = q.col_i64(2);
    p.supplier_name      = q.col_text(3);
    p.status             = q.col_text(4);
    p.total_cents        = q.col_i64(5);
    p.notes              = q.col_text(6);
    p.created_by_username = q.col_text(7);
    p.created_at         = q.col_text(8);
    p.received_at        = q.col_text(9);
    p.units              = q.col_i64(10);
    return p;
}

std::string status_of(DatabaseManager& db, std::int64_t po_id, const std::string& action) {
    Stmt q(db, "SELECT status FROM purchase_orders WHERE id = ?1");
    q.bind(1, po_id);
    if (!q.step())
        throw ValidationError("purchase_order_repository: " + action + ": unknown PO id=" +
                              std::to_string(po_id));
    return q.col_text(0);
}

void load_lines(DatabaseManager& db, PurchaseOrder& po) {
    // received_units is the sum of PO_RECEIVE movements that reference this PO,
    // attributed per product (a PO has one line per product in this arc).
    // ?1 is the PO reference used to attribute PO_RECEIVE movements, ?2 is the id.
    Stmt q2(db,
        "SELECT l.id, l.product_id, COALESCE(pr.sku,''), COALESCE(pr.name,''), "
        "       l.quantity, l.unit_cost_cents, l.quantity * l.unit_cost_cents, "
        "       (SELECT COALESCE(SUM(m.delta),0) FROM stock_movements m "
        "         WHERE m.reason='PO_RECEIVE' AND m.reference = ?1 "
        "           AND m.product_id = l.product_id) "
        "FROM purchase_order_lines l LEFT JOIN products pr ON pr.id = l.product_id "
        "WHERE l.purchase_order_id = ?2 ORDER BY l.id");
    q2.bind(1, po.reference);
    q2.bind(2, po.id);
    while (q2.step()) {
        PurchaseOrderLine line;
        line.id               = q2.col_i64(0);
        line.product_id       = q2.col_i64(1);
        line.sku              = q2.col_text(2);
        line.name             = q2.col_text(3);
        line.quantity         = q2.col_i64(4);
        line.unit_cost_cents  = q2.col_i64(5);
        line.line_total_cents = q2.col_i64(6);
        line.received_units   = q2.col_i64(7);
        po.lines.push_back(line);
    }
}

} // namespace

std::int64_t PurchaseOrderRepository::create(
    std::int64_t actor_id, std::int64_t supplier_id,
    const std::vector<PurchaseOrderLineInput>& lines, const std::string& reference) {
    const Actor manager = require_manager(db_, actor_id, "purchase_order.create");
    if (lines.empty())
        throw ValidationError("purchase_order_repository: at least one line is required");

    Transaction tx(db_);

    {
        Stmt s(db_, "SELECT 1 FROM suppliers WHERE id = ?1 AND is_active = 1");
        s.bind(1, supplier_id);
        if (!s.step())
            throw ValidationError("purchase_order_repository: unknown or inactive supplier id=" +
                                  std::to_string(supplier_id));
    }

    std::int64_t total = 0;
    for (const auto& line : lines) {
        if (line.quantity <= 0)
            throw ValidationError("purchase_order_repository: quantities must be positive whole units");
        if (line.unit_cost_cents < 0)
            throw ValidationError("purchase_order_repository: unit cost must be >= 0");
        Stmt p(db_, "SELECT 1 FROM products WHERE id = ?1 AND is_active = 1");
        p.bind(1, line.product_id);
        if (!p.step())
            throw ValidationError("purchase_order_repository: unknown or inactive product id=" +
                                  std::to_string(line.product_id));
        total += line.quantity * line.unit_cost_cents;
    }

    const std::string ref = trim(reference);
    Stmt ins(db_,
        "INSERT INTO purchase_orders (reference, supplier_id, status, total_cents, created_by) "
        "VALUES (?1, ?2, 'DRAFT', ?3, ?4)");
    ins.bind(1, ref.empty() ? ("PO-" + std::to_string(manager.id)) : ref);
    ins.bind(2, supplier_id);
    ins.bind(3, total);
    ins.bind(4, manager.id);
    ins.step();
    const std::int64_t po_id = sqlite3_last_insert_rowid(db_.raw());

    Stmt line(db_,
        "INSERT INTO purchase_order_lines (purchase_order_id, product_id, quantity, unit_cost_cents) "
        "VALUES (?1, ?2, ?3, ?4)");
    for (const auto& l : lines) {
        line.reset();
        line.bind(1, po_id);
        line.bind(2, l.product_id);
        line.bind(3, l.quantity);
        line.bind(4, l.unit_cost_cents);
        line.step();
    }

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "PURCHASE_ORDER_CREATED";
    audit.entity_type  = "purchase_order";
    audit.entity_id    = po_id;
    audit.details_json = nlohmann::json{
        {"supplier_id", supplier_id}, {"total_cents", total},
        {"line_count", static_cast<std::int64_t>(lines.size())}}.dump();

    OutboxEntry out;
    out.entity_type  = "purchase_order";
    out.entity_id    = po_id;
    out.operation    = "CREATE";
    out.entity_key   = "purchase_order:" + std::to_string(po_id);
    out.payload_json = nlohmann::json{
        {"po_id", po_id}, {"status", "DRAFT"}, {"supplier_id", supplier_id},
        {"total_cents", total}, {"created_by", manager.id}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
    return po_id;
}

void PurchaseOrderRepository::send(std::int64_t actor_id, std::int64_t po_id) {
    const Actor manager = require_manager(db_, actor_id, "purchase_order.send");

    Transaction tx(db_);
    if (status_of(db_, po_id, "send") != "DRAFT")
        throw ValidationError("purchase_order_repository: send: only a DRAFT order can be sent");

    Stmt upd(db_, "UPDATE purchase_orders SET status = 'SENT' WHERE id = ?1");
    upd.bind(1, po_id);
    upd.step();

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "PURCHASE_ORDER_SENT";
    audit.entity_type  = "purchase_order";
    audit.entity_id    = po_id;
    audit.details_json = nlohmann::json{{"status", "SENT"}}.dump();

    OutboxEntry out;
    out.entity_type  = "purchase_order";
    out.entity_id    = po_id;
    out.operation    = "UPDATE";
    out.entity_key   = "purchase_order:" + std::to_string(po_id);
    out.payload_json = nlohmann::json{{"po_id", po_id}, {"status", "SENT"}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
}

void PurchaseOrderRepository::receive(std::int64_t actor_id, std::int64_t po_id,
                                      std::int64_t location_id) {
    const Actor manager = require_manager(db_, actor_id, "purchase_order.receive");
    LocationRepository(db_).require_active(location_id, "purchase_order.receive");

    Transaction tx(db_);

    const std::string status = status_of(db_, po_id, "receive");
    if (status != "SENT")
        throw ValidationError(
            "purchase_order_repository: receive: only a SENT order can be received (is " +
            status + ")");

    // Load the order's lines and the quantity still outstanding on each. A PO
    // has one line per product in this arc, so PO_RECEIVE movements are matched
    // by (reference, product_id).
    struct Line {
        std::int64_t product_id;
        std::int64_t ordered;
        std::int64_t already_received;
    };
    std::vector<Line> lines;
    std::string reference;
    {
        Stmt q(db_, "SELECT reference FROM purchase_orders WHERE id = ?1");
        q.bind(1, po_id);
        q.step();
        reference = q.col_text(0);
    }
    {
        Stmt q(db_,
            "SELECT l.product_id, l.quantity, "
            "       (SELECT COALESCE(SUM(m.delta),0) FROM stock_movements m "
            "         WHERE m.reason='PO_RECEIVE' AND m.reference = ?1 "
            "           AND m.product_id = l.product_id) "
            "FROM purchase_order_lines l WHERE l.purchase_order_id = ?2 ORDER BY l.id");
        q.bind(1, reference);
        q.bind(2, po_id);
        while (q.step()) lines.push_back({q.col_i64(0), q.col_i64(1), q.col_i64(2)});
    }
    for (const auto& l : lines) {
        if (l.already_received >= l.ordered)
            throw ValidationError(
                "purchase_order_repository: receive: product " + std::to_string(l.product_id) +
                " is already fully received");
    }

    Stmt mv(db_,
        "INSERT INTO stock_movements (product_id, location_id, delta, reason, reference, user_id) "
        "VALUES (?1, ?2, ?3, 'PO_RECEIVE', ?4, ?5)");
    Stmt upd(db_,
        "UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand + ?3, "
        "       updated_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') "
        "WHERE product_id = ?1 AND location_id = ?2");
    Stmt mk(db_,
        "INSERT OR IGNORE INTO inventory_balances (product_id, location_id, quantity_on_hand) "
        "VALUES (?1, ?2, 0)");

    std::int64_t received_total = 0;
    for (const auto& l : lines) {
        const std::int64_t qty = l.ordered - l.already_received;
        if (qty <= 0) continue;
        mv.reset();
        mv.bind(1, l.product_id);
        mv.bind(2, location_id);
        mv.bind(3, qty);
        mv.bind(4, reference);
        mv.bind(5, manager.id);
        mv.step();

        mk.reset();
        mk.bind(1, l.product_id);
        mk.bind(2, location_id);
        mk.step();

        upd.reset();
        upd.bind(1, l.product_id);
        upd.bind(2, location_id);
        upd.bind(3, qty);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("purchase_order_repository: receive: balance update failed");
        received_total += qty;
    }

    Stmt set_status(db_,
        "UPDATE purchase_orders SET status = 'RECEIVED', received_by = ?2, "
        "       received_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id = ?1");
    set_status.bind(1, po_id);
    set_status.bind(2, manager.id);
    set_status.step();

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "PURCHASE_ORDER_RECEIVED";
    audit.entity_type  = "purchase_order";
    audit.entity_id    = po_id;
    audit.details_json = nlohmann::json{
        {"status", "RECEIVED"}, {"location_id", location_id},
        {"units_received", received_total}}.dump();

    OutboxEntry out;
    out.entity_type  = "purchase_order";
    out.entity_id    = po_id;
    out.operation    = "UPDATE";
    out.entity_key   = "purchase_order:" + std::to_string(po_id);
    out.payload_json = nlohmann::json{
        {"po_id", po_id}, {"status", "RECEIVED"}, {"location_id", location_id},
        {"units_received", received_total}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
}

void PurchaseOrderRepository::cancel(std::int64_t actor_id, std::int64_t po_id) {
    const Actor manager = require_manager(db_, actor_id, "purchase_order.cancel");

    Transaction tx(db_);
    const std::string status = status_of(db_, po_id, "cancel");
    if (status != "DRAFT" && status != "SENT")
        throw ValidationError(
            "purchase_order_repository: cancel: a " + status + " order cannot be cancelled");

    Stmt upd(db_, "UPDATE purchase_orders SET status = 'CANCELLED' WHERE id = ?1");
    upd.bind(1, po_id);
    upd.step();

    AuditEntry audit;
    audit.user_id      = manager.id;
    audit.username     = manager.username;
    audit.action_type  = "PURCHASE_ORDER_CANCELLED";
    audit.entity_type  = "purchase_order";
    audit.entity_id    = po_id;
    audit.details_json = nlohmann::json{{"status", "CANCELLED"}, {"previous", status}}.dump();

    OutboxEntry out;
    out.entity_type  = "purchase_order";
    out.entity_id    = po_id;
    out.operation    = "UPDATE";
    out.entity_key   = "purchase_order:" + std::to_string(po_id);
    out.payload_json = nlohmann::json{{"po_id", po_id}, {"status", "CANCELLED"}}.dump();

    write_audit_and_enqueue(db_, audit, out);
    tx.commit();
}

std::vector<PurchaseOrder> PurchaseOrderRepository::list(int limit) {
    std::vector<PurchaseOrder> out;
    if (limit <= 0) limit = 200;
    Stmt q(db_, std::string("SELECT ") + kPoCols + kPoFrom + "ORDER BY p.id DESC LIMIT ?1");
    q.bind(1, limit);
    while (q.step()) out.push_back(read_po(q));
    return out;
}

std::optional<PurchaseOrder> PurchaseOrderRepository::find_by_id(std::int64_t po_id) {
    PurchaseOrder po;
    {
        Stmt q(db_, std::string("SELECT ") + kPoCols + kPoFrom + "WHERE p.id = ?1");
        q.bind(1, po_id);
        if (!q.step()) return std::nullopt;
        po = read_po(q);
    }
    load_lines(db_, po);
    return po;
}

} // namespace pos::db
