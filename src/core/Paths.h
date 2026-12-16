#pragma once

#include <string>

namespace pos::core {

// Directory containing the running executable (no trailing separator).
std::string executable_directory();

// Resolved absolute path of schema.sql, or an empty string when it cannot be
// found. Search order:
//   1. $POS_SCHEMA_PATH
//   2. <current working directory>/schema.sql
//   3. <executable dir>/schema.sql          (schema.sql is copied next to the
//                                            executable at build time)
//   4. <executable dir>/../../schema.sql     (out/build/<config> layout)
//   5. <executable dir>/../../../schema.sql
//   6. the configured source directory       (POS_APP_SOURCE_DIR, dev builds)
std::string schema_file_path();

// Per-user writable data directory:
//   %LOCALAPPDATA%\POSApp  (fallback %APPDATA%\POSApp, then the exe directory).
std::string data_directory();

// Absolute path of the SQLite database:
//   $POS_DB_PATH when set, otherwise <data directory>/pos_data.db.
// The parent directory is created when missing.
std::string database_file_path();

} // namespace pos::core
