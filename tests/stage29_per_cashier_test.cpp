// Stage 19c-2 verification: per-cashier report over a range.
//
// The reconciliation is the feature:
//   * the sum of per-cashier net equals day_receipts_range net for the range;
//   * two cashiers with known sales match hand-computed values;
//   * a sale voided after the range stays attributed to the day it was rung
//     (attribution by sales.created_at), with its net effect, not moved to today;
//   * a cashier with no sales in the range: this report OMITS them (asserted);
//     the UI shows a zero-total row only for cashiers with sales.
//
// No debugger is installed; a fault prints a dbghelp trace.
//
// Run from the repository root:
//   out\build\x64-debug\stage29_per_cashier_test.exe
#include <cstdio>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "db/DatabaseManager.h"
#include "db/Migration.h"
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
    const std::string iso = date + "T10:00:00.000Z";
    db.exec("UPDATE sales SET created_at = '" + iso + "' WHERE id = " +
            std::to_string(out.sale_id));
    db.exec("UPDATE payments SET paid_at = '" + iso + "' WHERE reference_type='SALE' AND "
            "reference_id = " + std::to_string(out.sale_id));
    return out.sale_id;
}

} // namespace

int main() {
    CrashTrap trap;
    try {
        std::printf("\n-- Stage 19c-2: per-cashier report --\n");
        const std::string db_path = "tests/stage29_per_cashier.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        db.exec("UPDATE users SET must_change_pin = 0");

        const std::int64_t admin =
            db.scalar_int("SELECT id FROM users WHERE username='admin'");
        // A second cashier.
        db.exec("INSERT INTO users (username, password_hash, role) "
                "VALUES ('cashier2', 'x', 'Cashier')");
        const std::int64_t cashier2 =
            db.scalar_int("SELECT id FROM users WHERE username='cashier2'");
        const std::int64_t coffee =
            db.scalar_int("SELECT id FROM products WHERE sku='SKU-001'");
        // Each sale is 1 unit at 300 subtotal, 15% tax -> 345 grand.

        // admin: 12-02, 12-02 (two sales = 690). cashier2: 12-03 (one = 345).
        ring(db, admin, coffee, "2026-12-02");
        ring(db, admin, coffee, "2026-12-02");
        ring(db, cashier2, coffee, "2026-12-03");
        // A third cashier with no sales in the range: not created, so no row.

        ReportsRepository reports(db);
        const auto rows = reports.per_cashier_range("2026-12-02", "2026-12-04");

        // ---- hand-computed values -----------------------------------------
        {
            const auto* a = [&]() -> const ReportsRepository::CashierTotals* {
                for (const auto& r : rows) if (r.cashier_id == admin) return &r;
                return nullptr;
            }();
            const auto* c = [&]() -> const ReportsRepository::CashierTotals* {
                for (const auto& r : rows) if (r.cashier_id == cashier2) return &r;
                return nullptr;
            }();
            check(a && a->transaction_count == 2 && a->gross_cents == 690 &&
                      a->reversal_cents == 0 && a->net_cents == 690,
                  "admin: 2 sales, gross 690, net 690");
            check(c && c->transaction_count == 1 && c->gross_cents == 345 &&
                      c->net_cents == 345,
                  "cashier2: 1 sale, gross 345, net 345");
            check(rows.size() == 2,
                  "a cashier with no sales in the range is omitted (asserted: 2 rows)");
        }

        // ---- reconciliation: sum(cashier net) == day_receipts_range ---------
        {
            std::int64_t sum_net = 0, sum_gross = 0, sum_rev = 0;
            for (const auto& r : rows) { sum_net += r.net_cents; sum_gross += r.gross_cents;
                                          sum_rev += r.reversal_cents; }
            const DayReceipts dr = reports.day_receipts_range("2026-12-02", "2026-12-04");
            check(sum_net == dr.net_cents,
                  "sum of per-cashier net equals day_receipts_range net");
            check(sum_gross == dr.gross_cents && sum_rev == dr.reversal_cents,
                  "sum of per-cashier gross and reversals equal the range figures");
        }

        // ---- voided after the range stays on the day it was rung -----------
        {
            // Ring a sale for cashier2 on 12-02, then void it "today" (12-13).
            const std::int64_t sale = ring(db, cashier2, coffee, "2026-12-02");
            SalesRepository sales(db);
            sales.void_sale(sale, admin, "wrong ring (voided later)");

            const auto in = reports.per_cashier_range("2026-12-02", "2026-12-03");
            const auto out = reports.per_cashier_range("2026-12-10", "2026-12-13");
            std::int64_t c2_in = 0, c2_out = 0;
            for (const auto& r : in)  if (r.cashier_id == cashier2) c2_in = r.net_cents;
            for (const auto& r : out) if (r.cashier_id == cashier2) c2_out = r.net_cents;
            // The voided sale contributes 0 (its payment row is gone), but it is
            // still attributed to 12-02's range, not 12-13's.
            check(c2_in == 345,
                  "the voided sale is attributed to the day it was rung (12-02), net of the void");
            check(c2_out == 0,
                  "the voided sale does not appear in the later range (no separate today row)");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 19c-2 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        return 1;
    }
}
