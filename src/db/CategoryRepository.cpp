#include "CategoryRepository.h"

#include "Authz.h"
#include "Outbox.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

namespace pos::db {
namespace {

constexpr const char* kCategoryCols =
    "c.id, c.name, COALESCE(c.description,''), c.is_active";

Category read_category(Stmt& q) {
    Category c;
    c.id          = q.col_i64(0);
    c.name        = q.col_text(1);
    c.description = q.col_text(2);
    c.is_active   = q.col_i64(3) != 0;
    return c;
}

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

// A caller-side validation error; stable prefix so tests can assert on it.
// Derived publicly so catch (const std::invalid_argument&) still works.
struct ValidationError : std::invalid_argument {
    explicit ValidationError(const std::string& what) : std::invalid_argument(what) {}
};

std::string require_name(const std::string& raw) {
    const std::string name = trim(raw);
    if (name.empty())
        throw ValidationError("category_repository: name must not be empty");
    return name;
}

Category load_or_throw(DatabaseManager& db, std::int64_t id, const std::string& what) {
    Stmt q(db, std::string("SELECT ") + kCategoryCols + " FROM categories c WHERE c.id = ?1");
    q.bind(1, id);
    if (!q.step()) throw ValidationError(what + ": unknown category id=" + std::to_string(id));
    return read_category(q);
}

void ensure_name_free(DatabaseManager& db, const std::string& name, std::int64_t exclude_id) {
    Stmt q(db, "SELECT id FROM categories WHERE name = ?1 AND id <> ?2");
    q.bind(1, name);
    q.bind(2, exclude_id);
    if (q.step())
        throw ValidationError("category_repository: a category named '" + name +
                              "' already exists");
}

} // namespace

std::vector<Category> CategoryRepository::list(bool include_inactive) {
    std::vector<Category> out;
    Stmt q(db_, std::string("SELECT ") + kCategoryCols +
                   ", (SELECT COUNT(*) FROM products p WHERE p.category_id = c.id) "
                   "FROM categories c " +
                   (include_inactive ? "" : "WHERE c.is_active = 1 ") +
                   "ORDER BY c.name");
    while (q.step()) {
        Category c = read_category(q);
        c.product_count = q.col_i64(4);
        out.push_back(c);
    }
    return out;
}

std::optional<Category> CategoryRepository::find_by_id(std::int64_t id) {
    Stmt q(db_, std::string("SELECT ") + kCategoryCols + " FROM categories c WHERE c.id = ?1");
    q.bind(1, id);
    if (!q.step()) return std::nullopt;
    return read_category(q);
}

std::optional<Category> CategoryRepository::find_by_name(const std::string& name) {
    Stmt q(db_, std::string("SELECT ") + kCategoryCols + " FROM categories c WHERE c.name = ?1");
    q.bind(1, name);
    if (!q.step()) return std::nullopt;
    return read_category(q);
}

std::int64_t CategoryRepository::create(std::int64_t actor_id,
                                        const std::string& name,
                                        const std::string& description) {
    const Actor manager = require_manager(db_, actor_id, "category.create");
    const std::string clean_name = require_name(name);
    const std::string clean_desc = trim(description);

    Transaction tx(db_);
    ensure_name_free(db_, clean_name, 0);

    Stmt ins(db_, "INSERT INTO categories (name, description, is_active) VALUES (?1, ?2, 1)");
    ins.bind(1, clean_name);
    ins.bind(2, clean_desc);
    ins.step();
    const std::int64_t id = sqlite3_last_insert_rowid(db_.raw());

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "CATEGORY_CREATED";
    audit.entity_type = "category";
    audit.entity_id   = id;
    audit.details_json = nlohmann::json{
        {"name", clean_name}, {"description", clean_desc}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type = "category";
    sync_row.entity_id   = id;
    sync_row.operation   = "CREATE";
    sync_row.payload_json = nlohmann::json{
        {"id", id}, {"name", clean_name}, {"description", clean_desc},
        {"is_active", true}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
    return id;
}

void CategoryRepository::update(std::int64_t actor_id,
                                std::int64_t category_id,
                                const std::string& name,
                                const std::string& description) {
    const Actor manager = require_manager(db_, actor_id, "category.update");
    const std::string clean_name = require_name(name);
    const std::string clean_desc = trim(description);

    Transaction tx(db_);
    const Category before = load_or_throw(db_, category_id, "category_repository: update");
    ensure_name_free(db_, clean_name, category_id);

    {
        Stmt upd(db_, "UPDATE categories SET name = ?2, description = ?3 WHERE id = ?1");
        upd.bind(1, category_id);
        upd.bind(2, clean_name);
        upd.bind(3, clean_desc);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("category_repository: update affected no row");
    }

    // Keep the legacy display text in sync with the canonical name.
    if (before.name != clean_name) {
        Stmt sync_legacy(db_, "UPDATE products SET category = ?2 WHERE category_id = ?1");
        sync_legacy.bind(1, category_id);
        sync_legacy.bind(2, clean_name);
        sync_legacy.step();
    }

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = "CATEGORY_UPDATED";
    audit.entity_type = "category";
    audit.entity_id   = category_id;
    audit.details_json = nlohmann::json{
        {"previous_name", before.name},
        {"name", clean_name},
        {"description", clean_desc}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type = "category";
    sync_row.entity_id   = category_id;
    sync_row.operation   = "UPDATE";
    sync_row.payload_json = nlohmann::json{
        {"id", category_id}, {"name", clean_name}, {"description", clean_desc},
        {"is_active", before.is_active}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

void CategoryRepository::set_active(std::int64_t actor_id,
                                    std::int64_t category_id,
                                    bool active) {
    const Actor manager = require_manager(db_, actor_id, "category.set_active");

    Transaction tx(db_);
    const Category before = load_or_throw(db_, category_id, "category_repository: set_active");
    if (before.is_active == active) {
        // Nothing to change and nothing to record; unwind instead of commit.
        tx.rollback();
        return;
    }

    {
        Stmt upd(db_, "UPDATE categories SET is_active = ?2 WHERE id = ?1");
        upd.bind(1, category_id);
        upd.bind(2, active ? 1 : 0);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("category_repository: set_active affected no row");
    }

    AuditEntry audit;
    audit.user_id     = manager.id;
    audit.username    = manager.username;
    audit.action_type = active ? "CATEGORY_ACTIVATED" : "CATEGORY_DEACTIVATED";
    audit.entity_type = "category";
    audit.entity_id   = category_id;
    audit.details_json = nlohmann::json{
        {"name", before.name}, {"is_active", active}}.dump();

    OutboxEntry sync_row;
    sync_row.entity_type = "category";
    sync_row.entity_id   = category_id;
    sync_row.operation   = "UPDATE";
    sync_row.payload_json = nlohmann::json{
        {"id", category_id}, {"name", before.name},
        {"description", before.description}, {"is_active", active}}.dump();

    write_audit_and_enqueue(db_, audit, sync_row);
    tx.commit();
}

} // namespace pos::db
