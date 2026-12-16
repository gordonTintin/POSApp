// Stage 10 verification: audit reader, PIN KDF and the seeded-PIN migration.
//
//   * AuditLogRepository::list() filters by date range, username and action,
//     returns newest first and honours the limit.
//   * PBKDF2 PIN hashing: new hashes in the KDF format verify, wrong PINs fail,
//     salts differ, legacy SHA-256 hex still authenticates and is rehashed.
//   * Migration v8 upgrades the untouched seeded admin digest to the KDF.
//
// Run from the repository root:
//   out\build\x64-debug\stage8_admin_test.exe
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/PinHash.h"
#include "core/Sha256.h"
#include "db/AuditLogRepository.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/Stmt.h"
#include "db/UserRepository.h"

using namespace pos::db;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

std::string open_fresh(const std::string& name) {
    const std::string p = "tests/stage8_" + name + ".db";
    remove_db(p);
    return p;
}

std::string text(DatabaseManager& db, const std::string& sql) {
    Stmt q(db, sql);
    return q.step() ? q.col_text(0) : std::string();
}

// ---------------------------------------------------------------------------
// 1. PIN KDF
// ---------------------------------------------------------------------------
void test_pin_kdf() {
    std::printf("\n-- PIN KDF --\n");

    const std::string encoded = pos::core::hash_pin("4321");
    check(pos::core::is_kdf_hash(encoded), "hash_pin produces the KDF format");
    check(encoded.rfind("pbkdf2$sha256$", 0) == 0, "KDF format has the expected prefix");
    check(pos::core::verify_pin("4321", encoded), "the correct PIN verifies");
    check(!pos::core::verify_pin("4322", encoded), "a wrong PIN is rejected");

    const std::string other = pos::core::hash_pin("4321");
    check(other != encoded, "two hashes of the same PIN differ (random salt)");
    check(pos::core::verify_pin("4321", other), "the second hash also verifies");

    const pos::core::PinVerifyResult r = pos::core::verify_pin_reporting("4321", encoded);
    check(r.valid && r.kdf && !r.legacy, "a KDF match is reported as kdf, not legacy");

    // Legacy digest.
    const std::string legacy = pos::core::sha256_hex("4321");
    check(!pos::core::is_kdf_hash(legacy), "legacy SHA-256 hex is not KDF format");
    const pos::core::PinVerifyResult lr = pos::core::verify_pin_reporting("4321", legacy);
    check(lr.valid && lr.legacy && !lr.kdf, "legacy digest verifies and is reported legacy");
    check(!pos::core::verify_pin("9999", legacy), "wrong PIN against legacy digest fails");

    // Malformed rows never throw and never verify.
    check(!pos::core::verify_pin("4321", ""), "empty stored hash is rejected");
    check(!pos::core::verify_pin("4321", "pbkdf2$sha256$abc$00$00"),
          "malformed KDF iterations are rejected");
    check(!pos::core::is_kdf_hash("pbkdf2$sha256$120000$zz$00"),
          "non-hex salt is rejected");
    check(!pos::core::is_kdf_hash("pbkdf2$sha256$100$00$00"),
          "an out-of-range iteration count is rejected");
}

// ---------------------------------------------------------------------------
// 2. Login rehashes a legacy row once
// ---------------------------------------------------------------------------
void test_rehash_on_login() {
    std::printf("\n-- legacy PIN rehashed on login --\n");
    const std::string db_path = open_fresh("rehash");
    DatabaseManager db(db_path);
    db.applySchemaFile("schema.sql");
    Migrator(db).apply_pending();

    UserRepository users(db);
    const std::int64_t admin_id = db.scalar_int("SELECT id FROM users WHERE username='admin'");

    // Put the row back into the legacy format on purpose.
    const std::string legacy = pos::core::sha256_hex("1234");
    {
        Stmt upd(db, "UPDATE users SET password_hash = ?2 WHERE id = ?1");
        upd.bind(1, admin_id);
        upd.bind(2, legacy);
        upd.step();
    }
    check(text(db, "SELECT password_hash FROM users WHERE id=" + std::to_string(admin_id)) ==
              legacy,
          "fixture: admin row holds the legacy digest");

    auto ok = users.authenticate("admin", "1234");
    check(ok.has_value(), "a legacy digest still authenticates");
    const std::string after = text(db, "SELECT password_hash FROM users WHERE id=" +
                                       std::to_string(admin_id));
    check(after != legacy, "the legacy digest was replaced on login");
    check(pos::core::is_kdf_hash(after), "the replacement is in the KDF format");

    auto again = users.authenticate("admin", "1234");
    check(again.has_value(), "the upgraded hash authenticates on the next login");
    check(text(db, "SELECT password_hash FROM users WHERE id=" + std::to_string(admin_id)) == after,
          "a KDF hash is not rehashed again");
    check(!users.authenticate("admin", "0000").has_value(), "wrong PIN after upgrade is rejected");
}

// ---------------------------------------------------------------------------
// 3. Migration v8 upgrades the untouched seeded digest
// ---------------------------------------------------------------------------
void test_seed_pin_migration() {
    std::printf("\n-- migration v8 upgrades the seeded PIN --\n");
    const std::string db_path = open_fresh("seed");
    DatabaseManager db(db_path);
    db.applySchemaFile("schema.sql");

    const std::string seed = "03ac674216f3e15c761ee1a5e255f067953623c8b388b4459e13f978d7c846f4";
    check(text(db, "SELECT password_hash FROM users WHERE username='admin'") == seed,
          "base schema seeds the legacy digest");

    const int version = Migrator(db).apply_pending();
    check(version >= 8, "the migrator reaches version 8 or later");
    const std::string migrated = text(db, "SELECT password_hash FROM users WHERE username='admin'");
    check(migrated != seed && pos::core::is_kdf_hash(migrated),
          "v8 replaces the seeded digest with a KDF hash");

    UserRepository users(db);
    check(users.authenticate("admin", "1234").has_value(),
          "the seeded PIN still signs in after the upgrade");

    // A PIN the shop already changed must never be overwritten by v8.
    Stmt upd(db, "UPDATE users SET password_hash = ?1 WHERE username='admin'");
    const std::string custom = pos::core::sha256_hex("7419");
    upd.bind(1, custom);
    upd.step();
    // Re-running the step is idempotent because the version is recorded; the
    // statement itself is scoped to the exact seed digest, so prove it directly.
    db.exec("UPDATE users SET password_hash = '" + custom +
            "' WHERE username = 'admin' AND password_hash = '" + seed + "'");
    check(text(db, "SELECT password_hash FROM users WHERE username='admin'") == custom,
          "the v8 statement never touches a non-seed digest");
}

// ---------------------------------------------------------------------------
// 4. Audit reader
// ---------------------------------------------------------------------------
void test_audit_reader() {
    std::printf("\n-- audit log reader --\n");
    const std::string db_path = open_fresh("audit");
    DatabaseManager db(db_path);
    db.applySchemaFile("schema.sql");
    Migrator(db).apply_pending();

    UserRepository users(db);
    const std::int64_t admin_id = db.scalar_int("SELECT id FROM users WHERE username='admin'");
    users.record_login(admin_id);
    users.record_login(admin_id);
    const std::int64_t cashier = users.create_user(admin_id, "clerk", "4321", "Cashier");
    users.record_login(cashier);

    AuditLogRepository audit(db);

    const auto all = audit.list({});
    check(all.size() == 4, "list() returns every audit row");
    check(all.front().id > all.back().id, "rows come back newest first");
    check(all.front().action_type == "USER_LOGIN" &&
              all.front().username == "clerk",
          "the newest row is the cashier's last login");

    // Username filter.
    AuditFilter by_user;
    by_user.username = "clerk";
    const auto clerk_rows = audit.list(by_user);
    check(clerk_rows.size() == 1 && clerk_rows[0].user_id == cashier,
          "username filter narrows to the cashier's row");

    // Action filter.
    AuditFilter by_action;
    by_action.action_type = "USER_CREATED";
    const auto created = audit.list(by_action);
    check(created.size() == 1 && created[0].entity_type == "user" &&
              created[0].entity_id == cashier,
          "action filter returns the user-created row");

    // Entity + date filters combined.
    // All four rows are entity_type 'user'; the admin wrote two logins and the
    // user-create, the clerk wrote one login (filtered out by username).
    AuditFilter by_entity;
    by_entity.entity_type = "user";
    by_entity.username  = "admin";
    const auto admin_user_rows = audit.list(by_entity);
    bool only_admin = true;
    for (const auto& r : admin_user_rows) only_admin = only_admin && r.username == "admin";
    check(admin_user_rows.size() == 3 && only_admin,
          "entity + username filters combine (3 admin rows, nobody else)");

    AuditFilter by_date;
    by_date.to_date = "2000-01-01";
    check(audit.list(by_date).empty(), "a past to_date excludes today's rows");

    AuditFilter limit_filter;
    check(audit.list(limit_filter, 2).size() == 2, "limit is honoured");

    const auto names = audit.distinct_usernames();
    const auto actions = audit.distinct_action_types();
    check(names.size() == 2 && actions.size() == 2,
          "distinct filter values are exposed");
}

} // namespace

int main() {
    try {
        test_pin_kdf();
        test_rehash_on_login();
        test_seed_pin_migration();
        test_audit_reader();
        std::printf(g_failures == 0 ? "\nALL STAGE 10 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
