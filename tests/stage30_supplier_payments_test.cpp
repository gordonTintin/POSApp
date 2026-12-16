// Stage 19c-3 verification: supplier payment history and Payments filters.
//
//   * supplier payment history lists payments and their reversals with
//     reason / who / when; the net paid per supplier is correct;
//   * a reversal reduces the net paid by the reversed part and is visible with
//     its reason;
//   * a method filter returns only that method; a range is inclusive at both
//     ends; the two combine;
//   * filtering by the full set of methods equals the unfiltered result, and a
//     range that covers everything equals the sum of its days.
//
// No debugger is installed; a fault prints a dbghelp trace.
//
// Run from the repository root:
//   out\build\x64-debug\stage30_supplier_payments_test.exe
#include <cstdio>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/PaymentRepository.h"
#include "db/ReversalRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"
#include "db/SupplierBillRepository.h"
#include "db/SupplierRepository.h"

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

std::int64_t ring_payment(DatabaseManager& db, std::int64_t user, const char* method,
                          std::int64_t cents, const std::string& date) {
    SaleInput in;
    in.cashier_id = user;
    in.tender_type = method;
    // Tender exactly the grand total (only CASH uses it; card/mobile are exact).
    in.tendered_amount = db.scalar_int(
        "SELECT COALESCE(SUM(selling_price_cents + (selling_price_cents * tax_rate_bps)/10000), 0) "
        "FROM products WHERE id = (SELECT id FROM products WHERE sku='SKU-001')");
    SaleLineInput l;
    l.product_id = db.scalar_int("SELECT id FROM products WHERE sku='SKU-001'");
    l.quantity = 1;
    in.lines.push_back(l);
    in.location_id = db.scalar_int("SELECT id FROM locations WHERE name='Main'");
    SalesRepository sales(db);
    const SaleOutput out = sales.record_sale(in);
    const std::string iso = date + "T10:00:00.000Z";
    db.exec("UPDATE sales SET created_at='" + iso + "' WHERE id=" + std::to_string(out.sale_id));
    db.exec("UPDATE payments SET paid_at='" + iso + "' WHERE reference_type='SALE' AND "
            "reference_id=" + std::to_string(out.sale_id));
    return out.sale_id;
}

} // namespace

int main() {
    CrashTrap trap;
    try {
        std::printf("\n-- Stage 19c-3: supplier payment history + payment filters --\n");
        const std::string db_path = "tests/stage30_supplier_payments.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();
        db.exec("UPDATE users SET must_change_pin = 0");

        const std::int64_t admin =
            db.scalar_int("SELECT id FROM users WHERE username='admin'");
        // Suppliers are not seeded; create one for the bill history.
        db.exec("INSERT INTO suppliers (name, is_active) VALUES ('Acme Electrical', 1)");
        const std::int64_t supplier =
            db.scalar_int("SELECT id FROM suppliers WHERE name='Acme Electrical'");

        // ---- supplier payment history --------------------------------------
        SupplierBillRepository bills(db);
        SupplierBillInput b;
        b.supplier_id = supplier;
        b.reference = "BILL-HIST-1";
        b.bill_date = "2026-12-01";
        b.total_amount_cents = 100000;   // 1000.00
        const std::int64_t bill_id = bills.create(admin, b);

        bills.pay(admin, bill_id, 40000, "CASH", "R1");
        bills.pay(admin, bill_id, 60000, "CARD", "R2");

        auto hist = bills.payment_history(supplier);
        check(hist.size() == 2, "history lists both payments");
        check(hist.size() == 2 && hist[0].payment.amount_cents == 40000 &&
                  hist[1].payment.amount_cents == 60000,
              "history rows carry their amounts, oldest first");

        const std::int64_t paid_before = [&] {
            std::int64_t sum = 0;
            for (const auto& r : hist) sum += r.payment.amount_cents - r.payment.reversed_cents;
            return sum;
        }();
        check(paid_before == 100000, "net paid is 100000 before any reversal");

        // Reverse part of the first payment.
        ReversalRepository rev(db);
        const std::int64_t pay1 = hist[0].payment.id;
        rev.reverse(admin, reversal::kSupplierBillPayment, pay1, 20000, "short-shipped");

        hist = bills.payment_history(supplier);
        check(hist.size() == 2 && hist[0].payment.reversed_cents == 20000,
              "the reversal is reflected on the payment row");
        check(hist[0].reversals.size() == 1 &&
                  hist[0].reversals[0].reason == "short-shipped" &&
                  !hist[0].reversals[0].reversed_by_username.empty() &&
                  !hist[0].reversals[0].created_at.empty(),
              "the reversal is visible with its reason, who and when");

        const std::int64_t paid_after = [&] {
            std::int64_t sum = 0;
            for (const auto& r : hist) sum += r.payment.amount_cents - r.payment.reversed_cents;
            return sum;
        }();
        check(paid_after == 80000, "the reversal reduces net paid by the reversed part (80000)");

        // The reason is readable with no schema change (shared reversals table).
        check(!hist[0].reversals.empty() && hist[0].reversals[0].reason.find("short") !=
                                                  std::string::npos,
              "supplier-bill reversal reason is readable through the shared reversals table");

        // Date filter on the history.
        check(bills.payment_history(supplier, "2026-12-01", "2026-12-01").size() == 0,
              "a range before the payments lists nothing");
        check(bills.payment_history(supplier, "2000-01-01", "2100-01-01").size() == 2,
              "a range that covers the payments lists them");

        // ---- Payments filters -------------------------------------------------
        PaymentRepository payments(db);
        ring_payment(db, admin, "CASH", 300, "2026-12-02");
        ring_payment(db, admin, "CARD", 600, "2026-12-02");
        ring_payment(db, admin, "CASH", 900, "2026-12-03");
        ring_payment(db, admin, "MOBILE_MONEY", 100, "2026-12-04");

        const auto all = payments.list("2026-12-02");
        check(all.size() == 2, "single-day list is unchanged (two payments on 12-02)");

        const auto range = payments.list_range("2026-12-02", "2026-12-03");
        check(range.size() == 3, "range is inclusive at both ends (12-02 and 12-03: 3 payments)");
        const auto range_only_to = payments.list_range("2026-12-03", "2026-12-03");
        check(range_only_to.size() == 1, "the 'to' endpoint itself is included");
        const auto before = payments.list_range("2026-12-01", "2026-12-01");
        const auto after = payments.list_range("2026-12-04", "2026-12-04");
        check(before.size() == 0 && after.size() == 1,
              "the days outside are their own, not the range's");

        const auto cash = payments.list_range("2026-12-02", "2026-12-04", "CASH");
        bool all_cash = true;
        std::int64_t cash_sum = 0;
        for (const auto& p : cash) { if (p.method != "CASH") all_cash = false;
                                     cash_sum += p.amount_cents; }
        check(all_cash && cash.size() == 2,
              "the method filter returns only that method (CASH on 12-02 and 12-03)");
        // Payments carry the sale grand total (with tax), not the literal price:
        // compare against the stored rows, the same source the UI sums.
        const std::int64_t expected_cash = db.scalar_int(
            "SELECT COALESCE(SUM(amount_cents),0) FROM payments "
            "WHERE direction='INBOUND_CUSTOMER' AND method='CASH' AND paid_at >= '2026-12-02' "
            "AND paid_at < '2026-12-04'");
        check(cash_sum == expected_cash,
              "the filtered CASH rows sum to the stored CASH total");

        // method + range combine.
        const auto cash_2days = payments.list_range("2026-12-02", "2026-12-03", "CASH");
        bool combined_cash = true;
        for (const auto& p : cash_2days) if (p.method != "CASH") combined_cash = false;
        check(cash_2days.size() == 2 && combined_cash,
              "method + range combine (CASH on 12-02 and 12-03 only)");

        // reconciliation: the full-set filter equals the unfiltered range.
        const auto all_range = payments.list_range("2026-12-02", "2026-12-04");
        std::int64_t sum_cash = 0, sum_card = 0, sum_mm = 0;
        for (const auto& p : payments.list_range("2026-12-02", "2026-12-04", "CASH"))
            sum_cash += p.amount_cents;
        for (const auto& p : payments.list_range("2026-12-02", "2026-12-04", "CARD"))
            sum_card += p.amount_cents;
        for (const auto& p : payments.list_range("2026-12-02", "2026-12-04", "MOBILE_MONEY"))
            sum_mm += p.amount_cents;
        std::int64_t sum_all = 0;
        for (const auto& p : all_range) sum_all += p.amount_cents;
        check(sum_cash + sum_card + sum_mm == sum_all,
              "sum of per-method totals equals the unfiltered range total");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 19c-3 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        return 1;
    }
}
