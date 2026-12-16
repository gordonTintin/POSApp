#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace pos::core {

// All monetary values are int64 minor units (cents). Formatting to a
// decimal string happens only at the UI / receipt layer.

// Allocation-free formatter: writes the amount into the caller's buffer and
// returns the number of characters that would have been written (snprintf
// semantics). Use this in per-frame UI code to avoid heap churn.
//
// Overflow-safe: INT64_MIN is formatted correctly (the magnitude is computed
// in unsigned arithmetic instead of negating the signed value).
inline int format_money_into(char* buf,
                             std::size_t buf_size,
                             std::int64_t minor,
                             const char* symbol = "") {
    if (!buf || buf_size == 0) return 0;

    const bool negative = minor < 0;
    // Two's-complement magnitude without signed overflow.
    const std::uint64_t magnitude =
        negative ? (~static_cast<std::uint64_t>(minor) + 1u)
                 : static_cast<std::uint64_t>(minor);
    const std::uint64_t units     = magnitude / 100u;
    const unsigned       cents    = static_cast<unsigned>(magnitude % 100u);

    char* out   = buf;
    std::size_t space = buf_size;
    if (negative && space > 0) {
        *out++ = '-';
        --space;
    }

    const int n = std::snprintf(out, space, "%s%llu.%02u",
                                symbol ? symbol : "",
                                static_cast<unsigned long long>(units),
                                cents);
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<int>(out - buf) + n;
}

// Convenience wrapper for non-hot paths (receipts, logs).
inline std::string format_money(std::int64_t minor, const std::string& symbol = "") {
    char buf[80];
    format_money_into(buf, sizeof buf, minor, symbol.c_str());
    return std::string(buf);
}

} // namespace pos::core
