#pragma once

// UTC timestamp helpers in the formats the ledger uses.

#include <ctime>
#include <string>

namespace pos::core {

// "YYYY-MM-DDTHH:MM:SSZ" — matches the ledger's second-resolution timestamps.
inline std::string iso_now() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

// "YYYY-MM-DD" — the day key used by reports and due reminders (UTC).
inline std::string iso_today() {
    return iso_now().substr(0, 10);
}

// True for a well-formed YYYY-MM-DD date that also exists in the calendar.
inline bool is_iso_date(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    for (std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u})
        if (s[i] < '0' || s[i] > '9') return false;

    const int year  = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
    const int month = (s[5] - '0') * 10 + (s[6] - '0');
    const int day   = (s[8] - '0') * 10 + (s[9] - '0');
    if (year < 1970 || month < 1 || month > 12 || day < 1) return false;

    static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    const int max_day = (month == 2 && leap) ? 29 : kDays[month - 1];
    return day <= max_day;
}

} // namespace pos::core
