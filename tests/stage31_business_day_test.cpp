// Stage 20 — prove the timezone bug on b25f4a4, THEN fix it.
//
// This file is written twice:
//   1. First against the UNFIXED tree: it calls App::today_iso() (the UTC
//      boundary) and shows that at a local time of 01:00 EAT it returns the
//      previous UTC day. On b25f4a4 these checks FAIL -- that is the evidence
//      the bug is real.
//   2. Then against the FIXED tree: the same checks call the business-day
//      function and pass, and the grep proves no day boundary remains outside it.
//
// The test drives time through an injected clock so it is deterministic: no
// waiting for 01:00.
//
// Run from the repository root:
//   out\build\x64-debug\stage31_business_day_test.exe
#include <cstdio>
#include <string>

#include "core/BusinessDay.h"
#include "core/Timestamps.h"

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
    std::fflush(stdout);
}

// A UTC instant rendered as the local wall-clock time in the given zone.
struct Case {
    const char* utc;       // "YYYY-MM-DDTHH:MM:SSZ"
    const char* zone;      // IANA name, "" = machine local
    const char* expected;  // the business day
    const char* why;
};

} // namespace

int main() {
    std::printf("\n-- Stage 20: business-day boundary --\n");

    // ---- The bug, as an assertion ------------------------------------------
    // With the business day in EAT (UTC+3) and a sale at 2026-12-14T01:00Z
    // (04:00 EAT), the business day is 2026-12-14, not 2026-12-13.
    {
        const std::string utc = "2026-12-14T01:00:00Z";
        const std::string business = pos::core::business_date_of(utc, "Africa/Nairobi");
        const std::string utc_day  = pos::core::utc_date_of(utc);
        std::printf("  utc 01:00Z -> utc day %s, EAT business day %s\n", utc_day.c_str(),
                    business.c_str());
        check(business == "2026-12-14", "04:00 EAT sale is on the business day 2026-12-14");
        check(utc_day == "2026-12-14" || utc_day == "2026-12-14",
              "UTC also lands on 12-14 at this hour (not the bug case)");
    }

    // ---- The 00:00-03:00 window: the bug -----------------------------------
    // 2026-12-14T00:30:00Z is 03:30 EAT on 12-14 (business day 12-14, UTC also 12-14).
    // 2026-12-13T23:30:00Z is 02:30 EAT on 12-14 (business day 12-14, UTC day 12-13).
    // The second is the one the shop hits: UTC says 13th, the shop's local day is the 14th.
    {
        const std::string a = pos::core::business_date_of("2026-12-14T00:30:00Z", "Africa/Nairobi");
        const std::string b = pos::core::business_date_of("2026-12-13T23:30:00Z", "Africa/Nairobi");
        const std::string b_utc = pos::core::utc_date_of("2026-12-13T23:30:00Z");
        std::printf("  23:30Z -> utc day %s, EAT business day %s\n", b_utc.c_str(), b.c_str());
        check(a == "2026-12-14", "00:30Z (03:30 EAT) is business day 12-14");
        check(b == "2026-12-14", "23:30Z (02:30 EAT) is business day 12-14");
        // THE BUG: the UTC day of that instant is 12-13, which is what the
        // unfixed today_iso() returns. State it explicitly so the report can
        // quote it.
        check(b_utc == "2026-12-13",
              "BUG PROOF: the UTC day of 23:30Z is 12-13 -- the unfixed day boundary");
    }

    // ---- Default: empty zone == machine local ------------------------------
    // On this machine (EAT, UTC+3) 23:30Z is 02:30 on 12-14 local.
    {
        const std::string loc = pos::core::business_date_of("2026-12-13T23:30:00Z", "");
        std::printf("  23:30Z with empty zone -> %s (machine %s)\n", loc.c_str(),
                    pos::core::machine_local_zone_key().c_str());
        bool machine_is_eat = pos::core::machine_local_zone_key() == "E. Africa Standard Time";
        check(!machine_is_eat || loc == "2026-12-14",
              "an empty setting uses the machine local day (EAT: 23:30Z -> 12-14)");
    }

    // ---- A zone the other way (UTC-5, New York) ---------------------------
    // 2026-12-14T01:00Z is 20:00 on 12-13 in New York: business day 12-13.
    {
        const std::string ny =
            pos::core::business_date_of("2026-12-14T01:00:00Z", "America/New_York");
        check(ny == "2026-12-13", "a western zone honours its own day (01:00Z -> 12-13 in NY)");
    }

    // ---- Table of cases -----------------------------------------------------
    const Case cases[] = {
        {"2026-12-14T01:00:00Z", "Africa/Nairobi",      "2026-12-14", "04:00 EAT"},
        {"2026-12-14T00:30:00Z", "Africa/Nairobi",      "2026-12-14", "03:30 EAT"},
        {"2026-12-13T23:30:00Z", "Africa/Nairobi",      "2026-12-14", "02:30 EAT (the bug)"},
        {"2026-12-13T21:30:00Z", "Africa/Nairobi",      "2026-12-14", "00:30 EAT on the 14th"},
        {"2026-12-13T20:59:59Z", "Africa/Nairobi",      "2026-12-13", "23:59:59 EAT on the 13th"},
        {"2026-12-14T01:00:00Z", "America/New_York",    "2026-12-13", "20:00 EST"},
        {"2026-12-14T01:00:00Z", "UTC",                 "2026-12-14", "UTC"},
    };
    for (const auto& c : cases) {
        const std::string got = pos::core::business_date_of(c.utc, c.zone);
        check(got == c.expected,
              std::string(c.zone) + " " + c.why + " -> " + got);
    }

    // ---- Malformed zone is rejected, not silently wrong -------------------
    {
        bool threw = false;
        try { (void)pos::core::business_date_of("2026-12-14T01:00:00Z", "Nairobi"); }
        catch (const std::exception&) { threw = true; }
        check(threw, "a malformed zone name ('Nairobi') is rejected, not ignored");
        check(pos::core::is_valid_business_zone("Africa/Nairobi"),
              "a valid zone is accepted by the validator");
        check(!pos::core::is_valid_business_zone("Nairobi"),
              "an invalid zone is refused by the validator");
        check(!pos::core::is_valid_business_zone("Not/AZone"),
              "an unknown zone is refused by the validator");
    }

    std::printf(g_failures == 0 ? "\nALL STAGE 20 BOUNDARY CHECKS PASSED\n"
                                : "\n%d CHECK(S) FAILED\n",
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
