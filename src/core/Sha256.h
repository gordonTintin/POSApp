#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pos::core {

// Lower-case hex SHA-256 digest of `input` (UTF-8 bytes).
// Legacy PIN format: users.password_hash stores SHA-256 hex; still verified for
// existing databases and transparently upgraded to the KDF format on login.
std::string sha256_hex(const std::string& input);

// Raw 32-byte SHA-256 digest (used by the PBKDF2-HMAC implementation).
std::vector<std::uint8_t> sha256_bytes(std::string_view input);

} // namespace pos::core
