#include "Paths.h"

#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace pos::core {
namespace {

std::string env_value(const char* name) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string();
}

bool file_exists(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

} // namespace

std::string executable_directory() {
#ifdef _WIN32
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(),
                                           static_cast<DWORD>(buf.size()));
        if (n == 0) break;
        if (n < buf.size()) {
            return fs::path(std::wstring(buf.data(), n)).parent_path().string();
        }
        buf.resize(buf.size() * 2);
    }
#else
    std::error_code ec;
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return self.parent_path().string();
#endif
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    return ec ? std::string(".") : cwd.string();
}

std::string schema_file_path() {
    std::vector<fs::path> candidates;

    const std::string override_path = env_value("POS_SCHEMA_PATH");
    if (!override_path.empty()) candidates.emplace_back(override_path);

    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!ec) candidates.push_back(cwd / "schema.sql");

    const fs::path exe_dir = fs::path(executable_directory());
    candidates.push_back(exe_dir / "schema.sql");
    candidates.push_back(exe_dir / ".." / ".." / "schema.sql");
    candidates.push_back(exe_dir / ".." / ".." / ".." / "schema.sql");

#ifdef POS_APP_SOURCE_DIR
    candidates.emplace_back(fs::path(POS_APP_SOURCE_DIR) / "schema.sql");
#endif

    for (const auto& c : candidates) {
        if (!file_exists(c)) continue;
        std::error_code canon_ec;
        fs::path resolved = fs::weakly_canonical(c, canon_ec);
        if (canon_ec) resolved = c;
        return resolved.string();
    }
    return std::string();
}

std::string data_directory() {
    std::string base = env_value("LOCALAPPDATA");
    if (base.empty()) base = env_value("APPDATA");
    if (base.empty()) base = env_value("HOME");
    if (base.empty()) base = executable_directory();
    return (fs::path(base) / "POSApp").string();
}

std::string database_file_path() {
    const std::string override_path = env_value("POS_DB_PATH");
    if (!override_path.empty()) return override_path;

    const fs::path dir = fs::path(data_directory());
    std::error_code ec;
    fs::create_directories(dir, ec);
    return (dir / "pos_data.db").string();
}

} // namespace pos::core
