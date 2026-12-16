// Stage 19b-1 verification: Checkout hotkeys.
//
//   F1 = Complete sale, only on Checkout, only when the SAME guards the button
//        relies on pass (cart non-empty, tender covers the total, no dialog open).
//   F2 = Print last receipt, the same action as the button.
//   Enter is NOT a hotkey: it stays the scanner terminator in handle_event().
//
// F1 and F2 dispatch through App::dispatch_hotkey(), the single routing point
// handle_checkout_hotkeys() calls, so a test can drive the exact guards.
//
// No debugger is installed on this machine: on an unhandled exception this test
// walks the stack with dbghelp and prints a trace (see invariants-and-tests.md).
//
// Run from the repository root:
//   out\build\x64-debug\stage26_hotkeys_test.exe
#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/Stmt.h"
#include "ui/App.h"

#undef main

using namespace pos::db;
using pos::ui::App;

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

std::int64_t sale_count(DatabaseManager& db) {
    return db.scalar_int("SELECT COUNT(*) FROM sales");
}

pos::ui::CartLine line(std::int64_t product_id, std::int64_t unit_price, std::int64_t qty = 1) {
    pos::ui::CartLine l;
    l.product_id = product_id;
    l.quantity = qty;
    l.unit_price = unit_price;
    l.unit_cost = unit_price / 2;
    l.tax_rate_bps = 0;
    l.sku = "SKU-TEST";
    l.name = "Test item";
    return l;
}

} // namespace

int main() {
    CrashTrap trap;
    try {
        std::printf("\n-- Stage 19b-1: Checkout hotkeys --\n");
        const std::string db_path = "tests/stage26_hotkeys.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        App app(db);
        app.test_sign_in("admin", "1234");
        if (app.pin_change_required_for_test()) {
            app.test_pin_assign("1234", "8461", "8461");
            app.change_own_pin_for_test();
        }
        const std::int64_t coffee =
            db.scalar_int("SELECT id FROM products WHERE sku = 'SKU-001'");

        app.test_go_to(pos::ui::PageId::Checkout);

        // ---- F1: empty cart does nothing --------------------------------
        {
            const auto before = sale_count(db);
            app.test_set_cart({});
            app.test_set_tender(0, "1000");
            app.test_dispatch_hotkey(true, false);
            check(sale_count(db) == before, "F1 with an empty cart sells nothing");
            check(app.test_cart_size() == 0, "F1 with an empty cart leaves the cart alone");
        }

        // ---- F1: tender below total does nothing ------------------------
        {
            const auto before = sale_count(db);
            app.test_set_cart({line(coffee, 750)});
            app.test_set_tender(0, "5");      // total 750 minor; tendered KSh 5.00 = 500 minor < 750
            check(!app.test_can_complete_sale(),
                  "the tender guard refuses tender below the total (button and F1 agree)");
            app.test_dispatch_hotkey(true, false);
            check(sale_count(db) == before, "F1 with tender below the total sells nothing");
            check(app.test_cart_size() == 1, "F1 with tender below the total keeps the cart");
        }

        // ---- F1: valid cart completes exactly one sale ------------------
        {
            const auto before = sale_count(db);
            app.test_set_cart({line(coffee, 750)});
            app.test_set_tender(0, "1000");  // covers 750
            check(app.test_can_complete_sale(), "the tender guard accepts a covered total");
            app.test_dispatch_hotkey(true, false);
            check(sale_count(db) == before + 1, "F1 completes exactly one sale");
            check(app.test_cart_size() == 0, "F1 clears the cart, like the button");
        }

        // ---- F1 while a dialog is open does nothing ---------------------
        {
            const auto before = sale_count(db);
            app.test_set_cart({line(coffee, 750)});
            app.test_set_tender(0, "1000");
            app.open_adjust_confirm_for_test();   // a dialog is waiting
            app.test_dispatch_hotkey(true, false);
            check(sale_count(db) == before, "F1 with a dialog open sells nothing");
            check(app.test_cart_size() == 1, "F1 with a dialog open keeps the cart");
            app.cancel_adjust_confirm_for_test();
        }

        // ---- F2 prints exactly once -------------------------------------
        {
            app.test_set_cart({line(coffee, 750)});
            app.test_set_tender(0, "1000");
            app.test_dispatch_hotkey(true, false);   // record a sale
            const std::int64_t prints_before = app.test_print_count();
            app.test_dispatch_hotkey(false, true);
            check(app.test_print_count() == prints_before + 1, "F2 prints exactly once");
        }

        // ---- F2 with no prior receipt: no-op / error, assert actual -------
        {
            App fresh(db);
            fresh.test_sign_in("admin", "8461");
            fresh.test_go_to(pos::ui::PageId::Checkout);
            const std::int64_t prints_before = fresh.test_print_count();
            fresh.test_dispatch_hotkey(false, true);
            // print_last_receipt() sets "No receipt to print." and returns; it is
            // an error state, not a print.
            check(fresh.test_print_count() == prints_before,
                  "F2 with no prior receipt does not print");
            check(fresh.test_print_message() == "No receipt to print.",
                  "F2 with no prior receipt reports 'No receipt to print.'");
        }

        // ---- Enter is still the scanner terminator ----------------------
        // Regression: the SDL Enter handler feeds the scanner and does nothing
        // else. Read the source (the test runs from the repo root).
        {
            std::string src;
            if (FILE* f = std::fopen("src/ui/App.cpp", "rb")) {
                char buf[1 << 16];
                while (const std::size_t n = std::fread(buf, 1, sizeof buf, f))
                    src.append(buf, n);
                std::fclose(f);
            }
            const std::size_t h = src.find("void App::handle_event(");
            const std::size_t end = h == std::string::npos ? std::string::npos : src.find("\n}", h);
            const std::string handler =
                h == std::string::npos ? std::string() : src.substr(h, end - h);
            check(handler.find("SDLK_RETURN") != std::string::npos &&
                      handler.find("scanner_.feed_key('\\r')") != std::string::npos,
                  "Enter in handle_event() still feeds the scanner terminator");
            check(handler.find("complete_sale") == std::string::npos &&
                      handler.find("print_last_receipt") == std::string::npos,
                  "Enter is not bound to Complete sale or Print");
        }

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 19b-1 CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        return 1;
    }
}
