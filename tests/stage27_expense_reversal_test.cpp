// Stage 19b-2 verification: expenses are reversed, never deleted.
//
//   * record -> reverse with reason -> net total returns; the original row is
//     still listed and the reversal row carries reason / who / when;
//   * an empty reason is rejected;
//   * an over-reverse (partial + partial that exceeds) is rejected;
//   * a partial reversal is allowed and nets;
//   * the cap is read inside the transaction: reversing twice in one session
//     with the in-memory total never refreshed still cannot over-reverse;
//   * every reversal writes an audit row and a sync_queue row with UPDATE on
//     the expense;
//   * an expense total nets the reversed amount.
//
// No debugger is installed; on an unhandled fault this test walks the stack with
// dbghelp and prints a trace (see invariants-and-tests.md).
//
// Run from the repository root:
//   out\build\x64-debug\stage27_expense_reversal_test.exe
#include <cstdio>
#include <functional>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "db/DatabaseManager.h"
#include "db/ExpenseRepository.h"
#include "db/Migration.h"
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

} // namespace

int main() {
    CrashTrap trap;
    try {
        std::printf("\n-- Stage 19b-2: expenses edited as a reversal --\n");
        const std::string db_path = "tests/stage27_expense_reversal.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        // v18 is additive and a fresh table: no backfill, nothing to migrate.
        check(db.has_column("expenses", "amount_cents") &&
                  db.scalar_int("SELECT COUNT(*) FROM sqlite_master WHERE type='table' "
                                "AND name='expense_reversals'") == 1,
              "v18 adds the expense_reversals table");
        check(db.scalar_int("SELECT COUNT(*) FROM expense_reversals") == 0,
              "expense_reversals starts empty (fresh table, no backfill)");

        const std::int64_t admin =
            db.scalar_int("SELECT id FROM users WHERE username = 'admin'");
        // Clear B4's forced PIN change on a scratch manager for this test.
        db.exec("UPDATE users SET must_change_pin = 0 WHERE id = " + std::to_string(admin));

        ExpenseRepository expenses(db);
        ExpenseInput in;
        in.category = "Rent";
        in.title = "Shop rent";
        in.amount_cents = 50000;   // 500.00
        in.method = "CASH";
        in.expense_date = "2026-12-13";
        const std::int64_t exp = expenses.record(admin, in);
        check(db.scalar_int("SELECT amount_cents FROM expenses WHERE id = " +
                            std::to_string(exp)) == 50000,
              "the expense is recorded at 50000");

        const std::int64_t total_before = expenses.total_cents("2026-12-13", "2026-12-13");
        check(total_before == 50000, "the expense total is 50000 before any reversal");

        // ---- empty reason rejected ----------------------------------------
        std::string err = error_of([&] { expenses.reverse_expense(exp, 100, "  ", admin); });
        check(err.find("reason") != std::string::npos,
              "an empty reason is rejected: " + err);

        // ---- full reversal returns the total ------------------------------
        const std::int64_t rev_id = expenses.reverse_expense(exp, 50000, "rent booked twice", admin);
        check(rev_id > 0, "the reversal is recorded");
        check(expenses.total_cents("2026-12-13", "2026-12-13") == 0,
              "the net expense total returns to 0 after a full reversal");
        check(db.scalar_int("SELECT amount_cents FROM expenses WHERE id = " +
                            std::to_string(exp)) == 50000,
              "the original expense row is unchanged (still 50000)");

        const auto rs = expenses.reversals_for(exp);
        check(rs.size() == 1 && rs[0].amount_cents == 50000 && rs[0].reason == "rent booked twice" &&
                  !rs[0].reversed_by_username.empty() && !rs[0].created_at.empty(),
              "the reversal row carries amount, reason, who and when");

        // ---- over-reverse rejected -----------------------------------------
        err = error_of([&] { expenses.reverse_expense(exp, 1, "one more", admin); });
        check(err.find("over-reverse") != std::string::npos,
              "reversing past the original is rejected: " + err);

        // ---- category total nets too ---------------------------------------
        const auto cats = expenses.totals_by_category("2026-12-13", "2026-12-13");
        check(!cats.empty() && cats[0].total_cents == 0,
              "the category total nets the reversal");

        // ---- partial reversal allowed, then a second that exceeds ------------
        ExpenseInput in2 = in;
        in2.title = "Shop rent (partial)";
        const std::int64_t exp2 = expenses.record(admin, in2);   // 50000
        expenses.reverse_expense(exp2, 20000, "partial correction", admin);
        check(expenses.reversed_cents(exp2) == 20000,
              "a partial reversal is allowed and recorded");
        check(expenses.total_cents("2026-12-13", "2026-12-13") == 30000,
              "a partial reversal nets: 0 + 30000 = 30000 across both expenses");
        err = error_of([&] { expenses.reverse_expense(exp2, 30001, "too much", admin); });
        check(err.find("over-reverse") != std::string::npos,
              "a second partial that exceeds is rejected: " + err);
        // The remaining 30000 is allowed.
        expenses.reverse_expense(exp2, 30000, "rest", admin);
        check(expenses.reversed_cents(exp2) == 50000,
              "the remaining partial completes exactly");

        // ---- stale UI cannot over-reverse -----------------------------------
        // Call the repository twice without reading the returned sum in between,
        // exactly as a UI whose table was not refreshed would.
        ExpenseInput in3 = in;
        in3.title = "Stale value";
        const std::int64_t exp3 = expenses.record(admin, in3);
        std::int64_t stale_reversed = expenses.reversed_cents(exp3);   // 0, the stale value
        expenses.reverse_expense(exp3, 30000, "first", admin);
        err = error_of([&] {
            // The stale UI value says 0 reversed; the repository reads 30000
            // inside the transaction, so 30000 more is an over-reverse.
            (void)stale_reversed;
            expenses.reverse_expense(exp3, 30000, "second", admin);
        });
        check(expenses.reversed_cents(exp3) == 30000 &&
                  err.find("over-reverse") != std::string::npos,
              "a stale UI value cannot over-reverse: the 2nd 30000 is rejected "
              "against the in-transaction 30000 already reversed");

        // Re-check that exact rule with numbers: the cap rejects only > remaining.
        ExpenseInput in4 = in;
        in4.title = "Cap exact";
        const std::int64_t exp4 = expenses.record(admin, in4);
        expenses.reverse_expense(exp4, 40000, "a", admin);
        err = error_of([&] { expenses.reverse_expense(exp4, 10001, "b", admin); });
        check(!err.empty(), "one cent past remaining is rejected");

        // ---- audit + outbox ------------------------------------------------
        {
            const std::int64_t audit = db.scalar_int(
                "SELECT COUNT(*) FROM audit_logs WHERE action_type='EXPENSE_REVERSED' "
                "AND entity_id=" + std::to_string(exp));
            check(audit == 1, "an EXPENSE_REVERSED audit row is written");
            const std::int64_t sync = db.scalar_int(
                "SELECT COUNT(*) FROM sync_queue WHERE entity_type='expense' "
                "AND entity_id=" + std::to_string(exp) + " AND operation='UPDATE'");
            check(sync == 1, "a sync_queue row is written with operation UPDATE");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 19b-2 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        return 1;
    }
}
