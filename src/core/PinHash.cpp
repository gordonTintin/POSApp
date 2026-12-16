#include "PinHash.h"

#include "core/Sha256.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#endif

namespace pos::core {
namespace {

constexpr const char* kPrefix = "pbkdf2$sha256$";

std::string to_hex(const std::vector<std::uint8_t>& bytes) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (std::uint8_t b : bytes) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0f]);
    }
    return out;
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool from_hex(const std::string& text, std::vector<std::uint8_t>& out) {
    if (text.size() % 2 != 0) return false;
    out.clear();
    out.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int hi = hex_nibble(text[i]);
        const int lo = hex_nibble(text[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return true;
}

// Constant-time comparison; different lengths are unequal.
bool constant_time_equal(const std::vector<std::uint8_t>& a,
                         const std::vector<std::uint8_t>& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff |= a[i] ^ b[i];
    return diff == 0;
}

bool parse_kdf(const std::string& stored, std::uint32_t& iterations,
               std::string& salt, std::vector<std::uint8_t>& digest) {
    const std::string prefix = kPrefix;
    if (stored.compare(0, prefix.size(), prefix) != 0) return false;
    const std::string rest = stored.substr(prefix.size());
    const auto first = rest.find('$');
    if (first == std::string::npos) return false;
    const auto second = rest.find('$', first + 1);
    if (second == std::string::npos) return false;

    // Iterations: digits only, bounded so a malformed row cannot hang login.
    const std::string iter = rest.substr(0, first);
    if (iter.empty() || iter.size() > 7) return false;
    std::uint32_t value = 0;
    for (char c : iter) {
        if (c < '0' || c > '9') return false;
        value = value * 10u + static_cast<std::uint32_t>(c - '0');
    }
    iterations = value;
    if (iterations < 1000 || iterations > 1000000) return false;

    std::vector<std::uint8_t> salt_bytes;
    if (!from_hex(rest.substr(first + 1, second - first - 1), salt_bytes)) return false;
    if (salt_bytes.size() < 8) return false;
    if (!from_hex(rest.substr(second + 1), digest)) return false;
    if (digest.size() != 32) return false;
    salt = rest.substr(first + 1, second - first - 1);
    return true;
}

} // namespace

std::string pbkdf2_hmac_sha256(const std::string& pin, const std::string& salt,
                               std::uint32_t iterations) {
    // HMAC-SHA256(key = pin, msg). The SHA-256 block size is 64 bytes; keys
    // longer than that are hashed first per RFC 2104. The padded inner and
    // outer key blocks do not depend on the message, so they are built once
    // rather than on every one of the iteration rounds.
    constexpr std::size_t kBlock = 64;
    std::string key = pin;
    if (key.size() > kBlock) {
        const std::vector<std::uint8_t> hashed = sha256_bytes(key);
        key.assign(hashed.begin(), hashed.end());
    }
    key.resize(kBlock, '\0');
    std::string inner(kBlock, '\0');
    std::string outer(kBlock, '\0');
    for (std::size_t i = 0; i < kBlock; ++i) {
        inner[i] = static_cast<char>(key[i] ^ 0x36);
        outer[i] = static_cast<char>(key[i] ^ 0x5c);
    }
    // sha256_bytes takes a string_view: one allocation per hash (the input
    // copy inside it), no temporary concatenation strings.
    std::string inner_msg(inner);
    inner_msg.reserve(kBlock + 32);
    std::string outer_msg(outer);
    outer_msg.reserve(kBlock + 32);
    auto hmac = [&inner_msg, &outer_msg, kBlock](const std::string& msg) {
        inner_msg.resize(kBlock);
        inner_msg += msg;
        const std::vector<std::uint8_t> inner_hash = sha256_bytes(inner_msg);
        outer_msg.resize(kBlock);
        outer_msg.append(inner_hash.begin(), inner_hash.end());
        return sha256_bytes(outer_msg);
    };

    // One 32-byte output block: U1 = HMAC(salt || 0x00000001), then iterate.
    std::vector<std::uint8_t> u = hmac(salt + std::string("\x00\x00\x00\x01", 4));
    std::vector<std::uint8_t> t = u;
    for (std::uint32_t i = 1; i < iterations; ++i) {
        u = hmac(std::string(u.begin(), u.end()));
        for (std::size_t j = 0; j < t.size(); ++j) t[j] ^= u[j];
    }
    return std::string(t.begin(), t.end());
}

std::string random_salt_hex(std::size_t bytes) {
    std::vector<std::uint8_t> salt(bytes);
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, salt.data(), static_cast<ULONG>(salt.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0)
        return to_hex(salt);
#endif
    std::random_device rd;
    for (auto& b : salt) b = static_cast<std::uint8_t>(rd());
    return to_hex(salt);
}

std::string hash_pin(const std::string& pin) {
    const std::string salt = random_salt_hex();
    const std::string digest = pbkdf2_hmac_sha256(pin, salt, kPinKdfIterations);
    return std::string(kPrefix) + std::to_string(kPinKdfIterations) + "$" + salt + "$" +
           to_hex(std::vector<std::uint8_t>(digest.begin(), digest.end()));
}

bool is_kdf_hash(const std::string& stored) {
    std::uint32_t iterations = 0;
    std::string salt;
    std::vector<std::uint8_t> digest;
    return parse_kdf(stored, iterations, salt, digest);
}

PinVerifyResult verify_pin_reporting(const std::string& pin, const std::string& stored) {
    PinVerifyResult result;

    std::uint32_t iterations = 0;
    std::string salt;
    std::vector<std::uint8_t> expected;
    if (parse_kdf(stored, iterations, salt, expected)) {
        const std::string actual = pbkdf2_hmac_sha256(pin, salt, iterations);
        result.valid = constant_time_equal(
            std::vector<std::uint8_t>(actual.begin(), actual.end()), expected);
        result.kdf = result.valid;
        return result;
    }

    // Legacy: raw SHA-256 hex of the PIN.
    const std::string actual = sha256_hex(pin);
    bool match = stored.size() == actual.size();
    unsigned char diff = 0;
    for (std::size_t i = 0; match && i < stored.size(); ++i)
        diff |= static_cast<unsigned char>(stored[i] ^ actual[i]);
    result.valid  = match && diff == 0;
    result.legacy = result.valid;
    return result;
}

bool verify_pin(const std::string& pin, const std::string& stored) {
    return verify_pin_reporting(pin, stored).valid;
}

} // namespace pos::core
