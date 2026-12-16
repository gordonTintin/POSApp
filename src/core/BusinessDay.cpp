#include "core/BusinessDay.h"

#include "core/Timestamps.h"

#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace pos::core {
namespace {

// ---------------------------------------------------------------------------
// IANA -> Windows time-zone key (the accepted-names table only).
//
// Windows' "Time Zones" registry keys carry a Windows display name, not the IANA
// id, and this build has no ICU. This map is the standard Windows/IANA table
// (the one .NET's TimeZoneInfo and the Windows SDK use), limited to the regions a
// shop plausibly picks. The OFFSET is never taken from here: Windows supplies it
// (with DST and historical rules), so this list is only a name validator.
// A name not here is rejected; add a region with one line.
// ---------------------------------------------------------------------------
const std::map<std::string, std::string>& iana_to_windows() {
    static const std::map<std::string, std::string> m = {
        // Africa -- the shop's own region first.
        {"Africa/Nairobi",        "E. Africa Standard Time"},
        {"Africa/Dar_es_Salaam",  "E. Africa Standard Time"},
        {"Africa/Kampala",        "E. Africa Standard Time"},
        {"Africa/Addis_Ababa",    "E. Africa Standard Time"},
        {"Africa/Mogadishu",      "E. Africa Standard Time"},
        {"Africa/Djibouti",       "E. Africa Standard Time"},
        {"Africa/Asmara",         "E. Africa Standard Time"},
        {"Africa/Khartoum",       "E. Africa Standard Time"},
        {"Africa/Juba",           "E. Africa Standard Time"},
        {"Africa/Johannesburg",   "South Africa Standard Time"},
        {"Africa/Lusaka",         "South Africa Standard Time"},
        {"Africa/Harare",         "South Africa Standard Time"},
        {"Africa/Maputo",         "South Africa Standard Time"},
        {"Africa/Lilongwe",       "South Africa Standard Time"},
        {"Africa/Kigali",         "South Africa Standard Time"},
        {"Africa/Bujumbura",      "South Africa Standard Time"},
        {"Africa/Windhoek",       "Namibia Standard Time"},
        {"Africa/Cairo",          "Egypt Standard Time"},
        {"Africa/Casablanca",     "Morocco Standard Time"},
        {"Africa/Lagos",          "W. Central Africa Standard Time"},
        {"Africa/Douala",         "W. Central Africa Standard Time"},
        {"Africa/Accra",          "Greenwich Standard Time"},
        {"Africa/Dakar",          "Greenwich Standard Time"},
        // Europe.
        {"Europe/London",         "GMT Standard Time"},
        {"Europe/Paris",          "Romance Standard Time"},
        {"Europe/Madrid",         "Romance Standard Time"},
        {"Europe/Berlin",         "W. Europe Standard Time"},
        {"Europe/Rome",           "W. Europe Standard Time"},
        {"Europe/Athens",         "GTB Standard Time"},
        {"Europe/Istanbul",       "Turkey Standard Time"},
        {"Europe/Moscow",         "Russian Standard Time"},
        // Americas.
        {"America/New_York",      "Eastern Standard Time"},
        {"America/Toronto",       "Eastern Standard Time"},
        {"America/Chicago",       "Central Standard Time"},
        {"America/Denver",        "Mountain Standard Time"},
        {"America/Los_Angeles",   "Pacific Standard Time"},
        {"America/Sao_Paulo",     "E. South America Standard Time"},
        {"America/Mexico_City",   "Central Standard Time (Mexico)"},
        // Asia / Oceania.
        {"Asia/Dubai",            "Arabian Standard Time"},
        {"Asia/Karachi",          "Pakistan Standard Time"},
        {"Asia/Kolkata",          "India Standard Time"},
        {"Asia/Dhaka",            "Bangladesh Standard Time"},
        {"Asia/Jakarta",          "SE Asia Standard Time"},
        {"Asia/Shanghai",         "China Standard Time"},
        {"Asia/Singapore",        "Singapore Standard Time"},
        {"Asia/Manila",           "Singapore Standard Time"},
        {"Asia/Tokyo",            "Tokyo Standard Time"},
        {"Asia/Seoul",            "Korea Standard Time"},
        {"Australia/Sydney",      "AUS Eastern Standard Time"},
        {"Australia/Perth",       "W. Australia Standard Time"},
        {"Pacific/Auckland",      "New Zealand Standard Time"},
        // Controls.
        {"UTC",                   "UTC"},
        {"Etc/UTC",               "UTC"},
        {"GMT",                   "UTC"},
    };
    return m;
}

#ifdef _WIN32
// Reads the registry TZI for a Windows key into a TIME_ZONE_INFORMATION.
bool load_tzi(const std::string& key, TIME_ZONE_INFORMATION& tzi) {
    const std::string path = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones\\" + key;
    HKEY h = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS)
        return false;

    // TZI layout: LONG Bias; SYSTEMTIME Standard; SYSTEMTIME Daylight;
    //             LONG StandardBias; LONG DaylightBias  (44 bytes).
    struct RegTzi {
        LONG bias;
        SYSTEMTIME standard;
        SYSTEMTIME daylight;
        LONG standard_bias;
        LONG daylight_bias;
    } raw{};
    DWORD size = sizeof raw;
    const LONG rc = RegQueryValueExA(h, "TZI", nullptr, nullptr, reinterpret_cast<LPBYTE>(&raw),
                                     &size);
    RegCloseKey(h);
    if (rc != ERROR_SUCCESS || size < sizeof raw) return false;

    SYSTEMTIME std_t = raw.standard;
    SYSTEMTIME dlt_t = raw.daylight;
    // The registry stores local SYSTEMTIMEs without milliseconds; normalize so
    // the API accepts them.
    std_t.wMilliseconds = 0;
    dlt_t.wMilliseconds = 0;
    // A 0 month means the zone has no DST: TimeZoneInformation then needs a
    // canonical standard-only record, which a DST-free zone already has.
    if (dlt_t.wMonth == 0) dlt_t = std_t;
    // The atomic times need milliseconds = 0 and seconds = 0 per the API docs.
    std_t.wMilliseconds = 0;
    dlt_t.wMilliseconds = 0;

    tzi.Bias         = raw.bias;
    tzi.StandardDate = std_t;
    tzi.StandardBias = raw.standard_bias;
    tzi.DaylightDate = dlt_t;
    tzi.DaylightBias = raw.daylight_bias;
    return true;
}
#endif

std::tm parse_utc(const std::string& s) {
    if (s.size() < 19 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' ||
        s[16] != ':')
        throw std::invalid_argument("business_day: malformed UTC timestamp '" + s + "'");
    std::tm t{};
    t.tm_year = std::stoi(s.substr(0, 4)) - 1900;
    t.tm_mon  = std::stoi(s.substr(5, 2)) - 1;
    t.tm_mday = std::stoi(s.substr(8, 2));
    t.tm_hour = std::stoi(s.substr(11, 2));
    t.tm_min  = std::stoi(s.substr(14, 2));
    t.tm_sec  = std::stoi(s.substr(17, 2));
    return t;
}

} // namespace

bool is_valid_business_zone(const std::string& name) {
    if (name.empty()) return true;   // machine local
    return iana_to_windows().count(name) == 1;
}

std::string machine_local_zone_key() {
#ifdef _WIN32
    DYNAMIC_TIME_ZONE_INFORMATION dtzi{};
    if (GetDynamicTimeZoneInformation(&dtzi) == TIME_ZONE_ID_INVALID) return "UTC";
    char name[128]{};
    WideCharToMultiByte(CP_ACP, 0, dtzi.TimeZoneKeyName, -1, name, sizeof name, nullptr, nullptr);
    return name[0] ? std::string(name) : std::string("UTC");
#else
    return "UTC";
#endif
}

std::string utc_date_of(const std::string& utc_iso) {
    if (utc_iso.size() < 10)
        throw std::invalid_argument("business_day: malformed UTC timestamp '" + utc_iso + "'");
    return utc_iso.substr(0, 10);
}

std::string business_date_of(const std::string& utc_iso, const std::string& zone) {
    const std::tm t = parse_utc(utc_iso);

#ifdef _WIN32
    // Resolve the zone key: the setting's IANA name, or the machine's own key.
    std::string key;
    if (zone.empty()) {
        key = machine_local_zone_key();
    } else {
        const auto it = iana_to_windows().find(zone);
        if (it == iana_to_windows().end())
            throw std::invalid_argument("business_day: unknown timezone '" + zone + "'");
        key = it->second;
    }

    TIME_ZONE_INFORMATION tzi{};
    DYNAMIC_TIME_ZONE_INFORMATION dtzi{};
    SYSTEMTIME utc_st{};
    utc_st.wYear   = (WORD)(t.tm_year + 1900);
    utc_st.wMonth  = (WORD)(t.tm_mon + 1);
    utc_st.wDay    = (WORD)t.tm_mday;
    utc_st.wHour   = (WORD)t.tm_hour;
    utc_st.wMinute = (WORD)t.tm_min;
    utc_st.wSecond = (WORD)t.tm_sec;
    const std::wstring wkey(key.begin(), key.end());
    wcsncpy_s(dtzi.TimeZoneKeyName, wkey.c_str(), _TRUNCATE);
    dtzi.DynamicDaylightTimeDisabled = FALSE;

    SYSTEMTIME local_st{};
    if (!SystemTimeToTzSpecificLocalTimeEx(&dtzi, &utc_st, &local_st))
        throw std::invalid_argument("business_day: cannot convert '" + utc_iso + "' for zone '" +
                                    key + "'");

    char buf[16];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", local_st.wYear, local_st.wMonth,
                  local_st.wDay);
    return buf;
#else
    (void)zone;
    const std::tm tz = t;
    char buf[16];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", &tz);
    return buf;
#endif
}

std::string today_business_date(const std::string& zone) {
    return business_date_of(iso_now(), zone);
}

namespace {

// The UTC instant of local midnight at the start of `date` in `zone`, formatted
// as "YYYY-MM-DDTHH:MM:SSZ". Uses the same tz resolution as business_date_of.
std::string midnight_utc(const std::string& date_yyyy_mm_dd, const std::string& zone) {
#ifdef _WIN32
    const std::string key = zone.empty() ? machine_local_zone_key()
                                        : (iana_to_windows().count(zone) ? iana_to_windows().at(zone)
                                                                        : std::string());
    if (key.empty())
        throw std::invalid_argument("business_day: unknown timezone '" + zone + "'");

    SYSTEMTIME local_st{};
    local_st.wYear   = (WORD)std::stoi(date_yyyy_mm_dd.substr(0, 4));
    local_st.wMonth  = (WORD)std::stoi(date_yyyy_mm_dd.substr(5, 2));
    local_st.wDay    = (WORD)std::stoi(date_yyyy_mm_dd.substr(8, 2));
    local_st.wHour   = 0;
    local_st.wMinute = 0;
    local_st.wSecond = 0;

    DYNAMIC_TIME_ZONE_INFORMATION dtzi{};
    const std::wstring wkey(key.begin(), key.end());
    wcsncpy_s(dtzi.TimeZoneKeyName, wkey.c_str(), _TRUNCATE);
    // Convert local midnight back to UTC (Windows handles the zone's offset and
    // any DST rule in force at that instant).
    SYSTEMTIME utc_st{};
    if (!TzSpecificLocalTimeToSystemTimeEx(&dtzi, &local_st, &utc_st))
        throw std::invalid_argument("business_day: cannot resolve midnight for zone '" + key + "'");
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ", utc_st.wYear, utc_st.wMonth,
                  utc_st.wDay, utc_st.wHour, utc_st.wMinute, utc_st.wSecond);
    return buf;
#else
    const std::string iso = date_yyyy_mm_dd + "T00:00:00Z";
    return iso;
#endif
}

} // namespace

UtcWindow utc_window_for(const std::string& date_yyyy_mm_dd, const std::string& zone) {
    if (!is_iso_date(date_yyyy_mm_dd))
        throw std::invalid_argument("business_day: invalid date '" + date_yyyy_mm_dd + "'");
    UtcWindow w;
    w.start_iso = midnight_utc(date_yyyy_mm_dd, zone);
    // end = local midnight of (date + 1 day). Compute the next date from the
    // DATE, not from today, so the window is independent of "now".
    std::tm t{};
    t.tm_year = std::stoi(date_yyyy_mm_dd.substr(0, 4)) - 1900;
    t.tm_mon  = std::stoi(date_yyyy_mm_dd.substr(5, 2)) - 1;
    t.tm_mday = std::stoi(date_yyyy_mm_dd.substr(8, 2)) + 1;
    const std::time_t tt = _mkgmtime(&t);
    std::tm next{};
#ifdef _WIN32
    gmtime_s(&next, &tt);
#else
    gmtime_r(&tt, &next);
#endif
    char next_buf[16];
    std::strftime(next_buf, sizeof next_buf, "%Y-%m-%d", &next);
    w.end_iso = midnight_utc(next_buf, zone);
    return w;
}

UtcWindow utc_window_for_range(const std::string& from_yyyy_mm_dd,
                               const std::string& to_yyyy_mm_dd, const std::string& zone) {
    if (!is_iso_date(from_yyyy_mm_dd) || !is_iso_date(to_yyyy_mm_dd))
        throw std::invalid_argument("business_day: invalid range dates");
    if (from_yyyy_mm_dd > to_yyyy_mm_dd)
        throw std::invalid_argument("business_day: range start is after end");
    UtcWindow w = utc_window_for(to_yyyy_mm_dd, zone);
    w.start_iso = utc_window_for(from_yyyy_mm_dd, zone).start_iso;
    return w;
}

std::string business_date_offset(const std::string& zone, int days) {
    const std::string today = today_business_date(zone);
    std::tm t{};
    t.tm_year = std::stoi(today.substr(0, 4)) - 1900;
    t.tm_mon  = std::stoi(today.substr(5, 2)) - 1;
    t.tm_mday = std::stoi(today.substr(8, 2)) + days;
    const std::time_t tt = _mkgmtime(&t);
    std::tm out{};
#ifdef _WIN32
    gmtime_s(&out, &tt);
#else
    gmtime_r(&tt, &out);
#endif
    char buf[16];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", &out);
    return buf;
}

} // namespace pos::core
