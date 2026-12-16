#pragma once

// Salted PIN hashing (PBKDF2-HMAC-SHA256) plus the credential rules shared by
// the UI and the repository.
//
// Stored format (users.password_hash):
//   pbkdf2$sha256$<iterations>$<salt_hex>$<digest_hex>
//
// Legacy databases store the raw SHA-256 hex of the PIN. verify_pin() accepts
// both; verify_pin_reporting() tells the caller when a legacy digest matched so
// it can be rehashed to the KDF format on the next successful login.

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/Credentials.h"

namespace pos::core {

// PBKDF2 rounds. The in-tree SHA-256 is not hardware accelerated, so the cost
// is build dependent: ~34 us per round in this unoptimised Debug build (~0.7 s
// per sign-in), ~1.5 us per round in a /O2 Release build. Release therefore
// uses 310 000 rounds (~0.45 s per sign-in) for a stronger work factor; the
// count is stored inside every hash, so hashes made at a different count still
// verify and are never rejected or rewritten by changing this constant.
#ifdef NDEBUG
inline constexpr std::uint32_t kPinKdfIterations = 310000;   // Release
#else
inline constexpr std::uint32_t kPinKdfIterations = 20000;    // Debug
#endif
inline constexpr std::size_t   kPinSaltBytes     = 16;

struct PinVerifyResult {
    bool valid    = false;
    bool legacy   = false;   // matched a legacy SHA-256 hex digest
    bool kdf      = false;   // matched the current KDF format
};

// PBKDF2-HMAC-SHA256 over the PIN; returns the raw digest.
std::string pbkdf2_hmac_sha256(const std::string& pin, const std::string& salt,
                               std::uint32_t iterations);

// Random salt (hex) from the OS CSPRNG; falls back to std::random_device.
std::string random_salt_hex(std::size_t bytes = kPinSaltBytes);

// Hash a PIN for storage in the current KDF format.
std::string hash_pin(const std::string& pin);

// True when `stored` looks like the KDF format (vs. legacy SHA-256 hex).
bool is_kdf_hash(const std::string& stored);

// Constant-time verification against either format.
bool verify_pin(const std::string& pin, const std::string& stored);

// Verification with the matched format reported (used to upgrade legacy rows).
PinVerifyResult verify_pin_reporting(const std::string& pin, const std::string& stored);

} // namespace pos::core
