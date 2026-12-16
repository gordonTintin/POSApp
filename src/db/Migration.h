#pragma once

#include "DatabaseManager.h"

#include <string>
#include <vector>

namespace pos::db {

// One idempotent schema change. `columns` are added only when missing, so a
// partially migrated database resumes cleanly instead of failing on
// "duplicate column name".
struct ColumnAddition {
    const char* table;
    const char* column;
    const char* definition;   // e.g. "TEXT NOT NULL DEFAULT 'PCS' CHECK (...)"
};

struct MigrationStep {
    int         version;
    const char* name;
    std::vector<const char*> statements;   // idempotent SQL
    std::vector<ColumnAddition> columns;   // conditional ALTER TABLE ADD COLUMN
};

// Versioned, transactional schema migrator.
//
// The base schema lives in schema.sql (migration version 0). Everything
// added after that baseline is expressed as an ordered list of steps here.
// Each step runs inside its own BEGIN IMMEDIATE transaction and records its
// version in PRAGMA user_version (mirrored into app_settings.schema_version),
// so:
//   * a crash mid-migration leaves the database on the last completed step;
//   * apply_pending() can be called on every startup without doing any work.
class Migrator {
public:
    explicit Migrator(DatabaseManager& db) : db_(db) {}

    // Highest version known to this build.
    static int target_version();

    // Version currently recorded in the database (0 = base schema only).
    int current_version() const;

    // Applies every pending step. Returns the schema version after the run.
    int apply_pending();

    // Applies pending steps up to and including `target` (inclusive).
    // Used by the test suite to create a genuine partially-migrated database
    // and to verify that a later run resumes from it.
    int apply_up_to(int target);

    // Names of the steps applied during the last apply_pending() call.
    const std::vector<std::string>& applied_steps() const { return applied_; }

    // Names of all known steps, for diagnostics and tests.
    static std::vector<std::string> known_steps();

private:
    DatabaseManager&      db_;
    std::vector<std::string> applied_;
};

} // namespace pos::db
