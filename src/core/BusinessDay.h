#pragma once

// One business-day boundary, in the shop's timezone.
//
// The ledger stores UTC timestamps. A retail business day is a LOCAL calendar
// day -- a sale at 02:30 in Nairobi belongs to that local date, not the previous
// UTC date. Every "today" and every day/range predicate must go through this
// file, so the boundary can never drift between the Dashboard, Reports,
// Payments, Expenses and the counter checklist.
//
// `business_timezone` is an IANA name (e.g. "Africa/Nairobi"). Empty means the
// machine's local timezone, which is what an unattended install gets. A
// malformed name is rejected (is_valid_business_zone), never silently ignored.
//
// This is display of a *date*, not of a clock time: timestamps are still stored
// and compared in UTC, and a timestamp shown as HH:MM may stay UTC. Only the
// date boundary uses this setting.

#include <string>

namespace pos::core {

// Sentinel for "use the machine's local timezone" (the default setting).
inline constexpr const char* kMachineLocalZoneName = "";

// True when `name` is empty (machine local) or a zone this machine knows.
// Uses the platform tz database; no hardcoded list.
bool is_valid_business_zone(const std::string& name);

// The UTC date part of an ISO-8601 UTC timestamp ("YYYY-MM-DDTHH:MM:SS(.fff)?Z").
// Throws std::invalid_argument on a malformed timestamp.
std::string utc_date_of(const std::string& utc_iso);

// The business date (YYYY-MM-DD) of a UTC timestamp in `zone` (empty = machine
// local). Throws std::invalid_argument for an unknown zone or malformed
// timestamp -- never falls back silently.
std::string business_date_of(const std::string& utc_iso, const std::string& zone);

// The business date of "now" in `zone`.
std::string today_business_date(const std::string& zone);

// The business date `days` before today (negative = earlier). -1 is "yesterday".
// Computed on the business date, so a DST or month boundary is not a 86400-second
// subtraction.
std::string business_date_offset(const std::string& zone, int days);

// The UTC window [start, end) of one business date in `zone`: local midnight of
// `date` up to local midnight of the next day. Queries filter the stored UTC
// timestamps with `ts >= start AND ts < end`, which is exact in the business
// timezone (including DST changes, because the bounds come from the platform tz
// database, not a fixed offset).
struct UtcWindow {
    std::string start_iso;   // "YYYY-MM-DDTHH:MM:SSZ", inclusive
    std::string end_iso;     // "YYYY-MM-DDTHH:MM:SSZ", exclusive
};
UtcWindow utc_window_for(const std::string& date_yyyy_mm_dd, const std::string& zone);

// The window spanning an inclusive range [from, to]: local midnight of `from` to
// local midnight of `to + 1 day`.
UtcWindow utc_window_for_range(const std::string& from_yyyy_mm_dd,
                               const std::string& to_yyyy_mm_dd, const std::string& zone);

// The machine's local zone key as the platform names it (Windows:
// "E. Africa Standard Time"), for the default case. Exposed for tests.
std::string machine_local_zone_key();

} // namespace pos::core
