// Stage 19c-1 verification: inclusive date-range reports.
//
// The reconciliation is the feature:
//   * a range spanning three days equals the sum of its three single days
//     (daily_summary_range == sum of daily_summary for each day);
//   * range endpoints are inclusive (from and to included; from-1 / to+1 not);
//   * a day with no sales contributes 0, not a hole;
//   * from > to and a malformed date are rejected;
//   * day_receipts_range nets PAYMENT reversals inside the range and not outside.
//
// No debugger is installed; on an unhandled fault this test walks the stack with
// dbghelp and prints a trace (see invariants-and-tests.md).
//
// Run from the repository root:
//   out\build\x64-debug\stage28_range_reports_test.exe
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/ReversalRepository.h"
#include "db/ReportsRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"

#undef main

using namespace pos::db;

namespace {

#ifdef _WIN32
LONG WINAPI print_crash_stack(EXCEPTION_POINTERS* info) {
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    const auto* rec = info->ExceptionRecord;
    std::printf("\n=== FAULT 0x%08lx at %p\n", (unsigned long)rec->ExceptionCode,
                rec->ExceptionAddress);
    CONTEXT ctx = *info->ContextRecord;
    STACKFRAME64 f{};
    f.AddrPC.Offset = ctx.Rip; f.AddrPC.Mode = AddrModeFlat;
    f.AddrStack.Offset = ctx.Rsp; f.AddrStack.Mode = AddrModeFlat;
    f.AddrFrame.Offset = ctx.Rbp; f.AddrFrame.Mode = AddrModeFlat;
    char buf[sizeof(SYMBOL_INFO) + 512]{};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 512;
    IMAGEHLP_LINE64 line{}; line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
    for (int i = 0; i < 48; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &f, &ctx, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
        if (f.AddrPC.Offset == 0) break;
        DWORD64 d = 0; const char* n = "?";
        if (SymFromAddr(proc, f.AddrPC.Offset, &d, sym)) n = sym->Name;
        DWORD ld = 0;
        if (SymGetLineFromAddr64(proc, f.AddrPC.Offset, &ld, &line))
            std::printf("  #%02d %s +0x%llx (%s:%lu)\n", i, n, (unsigned long long)d,
                        line.FileName, line.LineNumber);
        else std::printf("  #%02d %s +0x%llx\n", i, n, (unsigned long long)d);
        std::fflush(stdout);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
struct CrashTrap { CrashTrap() { SetUnhandledExceptionFilter(print_crash_stack); } };
#else
struct CrashTrap {};
#endif

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) std::printf("ok   : %s\n", what.c_str());
    else { ++g_failures; std::printf("FAIL : %s\n", what.c_str()); }
    std::fflush(stdout);
}

void remove_db(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

std::string error_of(const std::function<void()>& fn) {
    try { fn(); return {}; }
    catch (const std::exception& ex) { return ex.what(); }
}

// A sale of one unit at 1000 cents on a given UTC date, by a given cashier.
std::int64_t ring(DatabaseManager& db, std::int64_t cashier, std::int64_t product,
                  const std::string& date) {
    SaleInput in;
    in.cashier_id = cashier;
    in.tender_type = "CASH";
    in.tendered_amount = 1000;
    SaleLineInput l;
    l.product_id = product;
    l.quantity = 1;
    in.lines.push_back(l);
    in.location_id = db.scalar_int("SELECT id FROM locations WHERE name='Main'");
    SalesRepository sales(db);
    const SaleOutput out = sales.record_sale(in);
    // Force created_at to the test date so ranges are deterministic. The payment
    // row's money date (paid_at) follows the sale for a normal cash sale.
    const std::string iso = date + "T10:00:00.000Z";
    db.exec("UPDATE sales SET created_at = '" + iso + "' WHERE id = " +
            std::to_string(out.sale_id));
    db.exec("UPDATE payments SET paid_at = '" + iso + "' WHERE reference_type='SALE' "
            "AND reference_id = " + std::to_string(out.sale_id));
    return out.sale_id;
}

} // namespace

int main() {
    CrashTrap trap;
    try {
        std::printf("\n-- Stage 19c-1: inclusive date-range reports --\n");
        const std::string db_path = "tests/stage28_range_reports.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        // Stage 20: pin the business timezone explicitly, so this test proves the
        // range/sum agreement holds under a NAMED zone (not just the machine's).
        db.exec("UPDATE app_settings SET value='Africa/Nairobi' WHERE key='business_timezone'");

        db.exec("UPDATE users SET must_change_pin = 0");
        const std::int64_t admin =
            db.scalar_int("SELECT id FROM users WHERE username='admin'");
        const std::int64_t coffee =
            db.scalar_int("SELECT id FROM products WHERE sku='SKU-001'");

        // Day 1, day 2 (empty), day 3. Plus a sale the day before and the day after.
        ring(db, admin, coffee, "2026-12-01");   // outside (from - 1)
        ring(db, admin, coffee, "2026-12-02");   // from
        ring(db, admin, coffee, "2026-12-02");   // from (second, 2 on day 1)
        ring(db, admin, coffee, "2026-12-04");   // to (day 3 of a 12-02..12-04 range)
        ring(db, admin, coffee, "2026-12-05");   // outside (to + 1)

        ReportsRepository reports(db);
        constexpr const char* kFrom = "2026-12-02";
        constexpr const char* kTo   = "2026-12-04";

        // ---- reconciliation: range == sum of days --------------------------
        {
            const DailySummary range = reports.daily_summary_range(kFrom, kTo);
            const DailySummary d1 = reports.daily_summary("2026-12-02");
            const DailySummary d2 = reports.daily_summary("2026-12-03");   // empty
            const DailySummary d3 = reports.daily_summary("2026-12-04");
            check(range.transaction_count == d1.transaction_count + d2.transaction_count +
                                                 d3.transaction_count,
                  "range count equals the sum of its three days");
            check(range.gross_sales_cents == d1.gross_sales_cents + d2.gross_sales_cents +
                                                 d3.gross_sales_cents,
                  "range gross equals the sum of its three days");
            check(range.subtotal_cents == d1.subtotal_cents + d2.subtotal_cents + d3.subtotal_cents &&
                      range.tax_cents == d1.tax_cents + d2.tax_cents + d3.tax_cents,
                  "range subtotal and tax equal the sum of its three days");
            check(range.transaction_count == 3,
                  "three sales: two on from, one on to (from-1 and to+1 excluded)");
            check(d2.transaction_count == 0 && d2.gross_sales_cents == 0,
                  "the empty middle day is zero, not absent");
        }

        // ---- endpoints inclusive, neighbours excluded ----------------------
        {
            const DailySummary only_from = reports.daily_summary_range(kFrom, kFrom);
            check(only_from.transaction_count == 2, "from is included (two sales on it)");
            const DailySummary only_to = reports.daily_summary_range(kTo, kTo);
            check(only_to.transaction_count == 1, "to is included (one sale on it)");
            const DailySummary before = reports.daily_summary_range("2026-12-01", "2026-12-01");
            const DailySummary after  = reports.daily_summary_range("2026-12-05", "2026-12-05");
            check(before.transaction_count == 1 && after.transaction_count == 1,
                  "the days immediately outside the range are their own sales, not the range's");
        }

        // ---- profit and tenders reconcile ---------------------------------
        {
            const ProfitSummary pr = reports.profit_summary_range(kFrom, kTo);
            const ProfitSummary p1 = reports.profit_summary("2026-12-02");
            const ProfitSummary p3 = reports.profit_summary("2026-12-04");
            check(pr.revenue_net_cents == p1.revenue_net_cents + p3.revenue_net_cents &&
                      pr.cost_cents == p1.cost_cents + p3.cost_cents,
                  "range profit equals the sum of its days (the empty day adds 0)");

            const auto tr = reports.tender_breakdown_range(kFrom, kTo);
            std::int64_t tr_cents = 0;
            for (const auto& t : tr) tr_cents += t.total_cents;
            check(tr_cents == reports.daily_summary_range(kFrom, kTo).gross_sales_cents,
                  "range tender total equals range gross");
        }

        // ---- bad ranges rejected -------------------------------------------
        check(!error_of([&] { reports.daily_summary_range("2026-12-05", "2026-12-02"); }).empty(),
              "from > to is rejected");
        check(!error_of([&] { reports.daily_summary_range("", "2026-12-04"); }).empty(),
              "an empty from is rejected");
        check(!error_of([&] { reports.daily_summary_range("not-a-date", "2026-12-04"); }).empty(),
              "a malformed date is rejected");

        // ---- reversals net inside the range only ----------------------------
        {
            // Ring a cash sale on 2026-12-10 with a payment row, then reverse it on
            // 2026-12-10; a second reversal's payment on 2026-12-10 is left alone.
            const std::int64_t sale = ring(db, admin, coffee, "2026-12-10");
            const std::int64_t pay = db.scalar_int(
                "SELECT id FROM payments WHERE direction='INBOUND_CUSTOMER' AND "
                "reference_type='SALE' AND reference_id=" + std::to_string(sale));
            // The payment amount is the sale's grand total (300 + 15% tax = 345).
            const std::int64_t pay_amt = db.scalar_int(
                "SELECT amount_cents FROM payments WHERE id = " + std::to_string(pay));

            ReversalRepository rev(db);
            const std::int64_t rev_id =
                rev.reverse(admin, reversal::kPayment, pay, pay_amt, "test reversal");
            // Reversals net by their own created_at (today); date this one to the
            // sale's day so the range semantics under test are exercised.
            db.exec("UPDATE reversals SET created_at = '2026-12-10T11:00:00.000Z' "
                    "WHERE id = " + std::to_string(rev_id));
            // Reversed within 12-10: the day nets to 0.
            check(reports.day_receipts("2026-12-10").net_cents == 0,
                  "a reversal on the same day nets the day to zero");

            // A range that starts after the reversal does not see it; the gross of
            // 12-10's sale is not counted at all there (the payment is on 12-10).
            const DayReceipts after = reports.day_receipts_range("2026-12-11", "2026-12-31");
            check(after.reversal_cents == 0 && after.gross_cents == 0,
                  "the reversal is not counted in a range that starts after it");

            // Now test the reversal is within a range: 12-10..12-10 range nets.
            check(reports.day_receipts_range("2026-12-10", "2026-12-10").net_cents == 0,
                  "day_receipts_range nets a reversal inside the range");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 19c-1 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        return 1;
    }
}
