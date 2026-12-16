#pragma once

#include <string>

// Shared credential rules. Kept separate so the UI can validate with exactly
// the same limits the repository enforces.
namespace pos::core {

inline constexpr std::size_t kMinPinLength = 4;
inline constexpr std::size_t kMaxPinLength = 32;
inline constexpr std::size_t kMinUsernameLength = 3;
inline constexpr std::size_t kMaxUsernameLength = 32;

// PINs are the only credential: 4-32 characters, no whitespace, at least one
// digit and not a run of a single repeated character ("1111").
inline bool is_valid_pin(const std::string& pin) {
    if (pin.size() < kMinPinLength || pin.size() > kMaxPinLength) return false;
    bool digit = false;
    for (char c : pin) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') return false;
        if (c >= '0' && c <= '9') digit = true;
    }
    if (!digit) return false;
    return !(pin.find_first_not_of(pin[0]) == std::string::npos);
}

// Usernames: 3-32 characters of [A-Za-z0-9._-].
inline bool is_valid_username(const std::string& name) {
    if (name.size() < kMinUsernameLength || name.size() > kMaxUsernameLength) return false;
    for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

} // namespace pos::core
