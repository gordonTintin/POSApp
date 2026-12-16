#include "SupplierRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

constexpr const char* kSupplierCols =
    "s.id, s.name, COALESCE(s.phone,''), COALESCE(s.contact_person,''), "
    "s.payment_terms_days, s.balance_due_cents, COALESCE(s.notes,''), s.is_active";

Supplier read_supplier(Stmt& q) {
    Supplier s;
    s.id                 = q.col_i64(0);
    s.name               = q.col_text(1);
    s.phone              = q.col_text(2);
    s.contact_person     = q.col_text(3);
    s.payment_terms_days = q.col_i64(4);
    s.balance_due_cents  = q.col_i64(5);
    s.notes              = q.col_text(6);
    s.is_active          = q.col_i64(7) != 0;
    return s;
}

struct ValidationError : std::invalid_argument {
    explicit ValidationError(const std::string& what) : std::invalid_argument(what) {}
};

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

void validate(const SupplierInput& in) {
    if (trim(in.name).empty())
        throw ValidationError("supplier_repository: name must not be empty");
    if (in.payment_terms_days < 0)
        throw ValidationError("supplier_repository: payment_terms_days must be >= 0");
}

void ensure_name_free(DatabaseManager& db, const std::string& name, std::int64_t exclude_id) {
    Stmt q(db, "SELECT id FROM suppliers WHERE name = ?1 AND id <> ?2");
    q.bind(1, name);
    q.bind(2, exclude_id);
    if (q.step())
        throw ValidationError("supplier_repository: a supplier named '" + name +
                              "' already exists");
}

Supplier load_or_throw(DatabaseManager& db, std::int64_t id, const std::string& what) {
    Stmt q(db, std::string("SELECT ") + kSupplierCols + " FROM suppliers s WHERE s.id = ?1");
    q.bind(1, id);
    if (!q.step()) throw ValidationError(what + ": unknown supplier id=" + std::to_string(id));
    return read_supplier(q);
}

nlohmann::json to_json(const Supplier& s) {
    return nlohmann::json{
        {"id", s.id}, {"name", s.name}, {"phone", s.phone},
        {"contact_person", s.contact_person},
        {"payment_terms_days", s.payment_terms_days},
        {"balance_due_cents", s.balance_due_cents},
        {"notes", s.notes}, {"is_active", s.is_active}};
}

} // namespace

std::vector<Supplier> SupplierRepository::list(bool include_inactive) {
    std::vector<Supplier> out;
    Stmt q(db_, std::string("SELECT ") + kSupplierCols +
                   ", (SELECT COUNT(*) FROM products p WHERE p.supplier_id = s.id) "
                   "FROM suppliers s " +
                   (include_inactive ? "" : "WHERE s.is_active = 1 ") +
                   "ORDER BY s.name");
    while (q.step()) {
        Supplier s = read_supplier(q);
        s.product_count = q.col_i64(8);
        out.push_back(s);
    }
    return out;
}

std::optional<Supplier> SupplierRepository::find_by_id(std::int64_t id) {
    Stmt q(db_, std::string("SELECT ") + kSupplierCols + " FROM suppliers s WHERE s.id = ?1");
    q.bind(1, id);
    if (!q.step()) return std::nullopt;
    return read_supplier(q);
}

std::optional<Supplier> SupplierRepository::find_by_name(const std::string& name) {
    Stmt q(db_, std::string("SELECT ") + kSupplierCols + " FROM suppliers s WHERE s.name = ?1");
    q.bind(1, name);
    if (!q.step()) return std::nullopt;
    return read_supplier(q);
}

std::int64_t SupplierRepository::create(std::int64_t actor_id, const SupplierInput& in) {
    const Actor manager = require_manager(db_, actor_id, "supplier.create");
    validate(in);
    const std::string name = trim(in.name);

    Transaction tx(db_);
    ensure_name_free(db_, name, 0);

    Stmt ins(db_,
        "INSERT INTO suppliers (name, phone, contact_person, payment_terms_days, notes, is_active) "
        "VALUES (?1, ?2, ?3, ?4, ?5, 1)");
    ins.bind(1, name);
    ins.bind(2, trim(in.phone));
    ins.bind(3, trim(in.contact_person));
    ins.bind(4, in.payment_terms_days);
    ins.bind(5, trim(in.notes));
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    const Supplier created = load_or_throw(db_, id, "supplier_repository: create");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "SUPPLIER_CREATED";
    audit.entity_type = "supplier";
    audit.entity_id   = id;
    audit.details_json = nlohmann::json{
        {"name", created.name}, {"contact_person", created.contact_person}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "supplier";
    sync_row.entity_id    = id;
    sync_row.operation    = "CREATE";
    sync_row.payload_json = to_json(created).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

void SupplierRepository::update(std::int64_t actor_id, std::int64_t supplier_id,
                                const SupplierInput& in) {
    const Actor manager = require_manager(db_, actor_id, "supplier.update");
    validate(in);
    const std::string name = trim(in.name);

    Transaction tx(db_);
    const Supplier before = load_or_throw(db_, supplier_id, "supplier_repository: update");
    ensure_name_free(db_, name, supplier_id);

    {
        Stmt upd(db_,
            "UPDATE suppliers SET name = ?2, phone = ?3, contact_person = ?4, "
            "       payment_terms_days = ?5, notes = ?6 WHERE id = ?1");
        upd.bind(1, supplier_id);
        upd.bind(2, name);
        upd.bind(3, trim(in.phone));
        upd.bind(4, trim(in.contact_person));
        upd.bind(5, in.payment_terms_days);
        upd.bind(6, trim(in.notes));
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("supplier_repository: update affected no row");
    }

    const Supplier after = load_or_throw(db_, supplier_id, "supplier_repository: update");

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "SUPPLIER_UPDATED";
    audit.entity_type = "supplier";
    audit.entity_id   = supplier_id;
    audit.details_json = nlohmann::json{
        {"previous_name", before.name}, {"name", after.name}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "supplier";
    sync_row.entity_id    = supplier_id;
    sync_row.operation    = "UPDATE";
    sync_row.payload_json = to_json(after).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

void SupplierRepository::set_active(std::int64_t actor_id, std::int64_t supplier_id,
                                    bool active) {
    const Actor manager = require_manager(db_, actor_id, "supplier.set_active");

    Transaction tx(db_);
    const Supplier before = load_or_throw(db_, supplier_id, "supplier_repository: set_active");
    if (before.is_active == active) {
        // Nothing to change and nothing to record; unwind instead of commit.
        tx.rollback();
        return;
    }

    {
        Stmt upd(db_, "UPDATE suppliers SET is_active = ?2 WHERE id = ?1");
        upd.bind(1, supplier_id);
        upd.bind(2, active ? 1 : 0);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("supplier_repository: set_active affected no row");
    }

    Supplier after = before;
    after.is_active = active;

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = active ? "SUPPLIER_ACTIVATED" : "SUPPLIER_DEACTIVATED";
    audit.entity_type = "supplier";
    audit.entity_id   = supplier_id;
    audit.details_json = nlohmann::json{
        {"name", before.name}, {"is_active", active}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type  = "supplier";
    sync_row.entity_id    = supplier_id;
    sync_row.operation    = "UPDATE";
    sync_row.payload_json = to_json(after).dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

} // namespace pos::db
