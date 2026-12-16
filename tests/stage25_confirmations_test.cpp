// Stage 19a verification: Apply adjustment is guarded by a per-dialog confirm.
//
// The seam is ConfirmDialog::answer (default: draw()). A test stubs exactly one
// dialog, so its call count is not contaminated by the other dialogs
// draw_confirmations() renders.
//
// No debugger is installed on this machine, so this test installs its own crash
// handler: on an unhandled exception it walks the stack with dbghelp and prints
// every frame, then exits. That is the stack trace the fix depends on.
//
// Run from the repository root:
//   out\build\x64-debug\stage25_confirmations_test.exe
#include <cstdio>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "db/Stmt.h"
#include "db/UserRepository.h"
#include "ui/App.h"

#undef main   // SDL2.h renames main; this console test has no SDL entry point

using namespace pos::db;
using pos::ui::App;
using pos::ui::ui::ConfirmDialog;

namespace {

#ifdef _WIN32
// Prints "module!symbol+offset (file:line)" for each frame, innermost first.
LONG WINAPI print_crash_stack(EXCEPTION_POINTERS* info) {
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);

    const auto* rec = info->ExceptionRecord;
    std::printf("\n=== FAULT 0x%08lx at address %p (thread %lu)\n",
                (unsigned long)rec->ExceptionCode, rec->ExceptionAddress,
                (unsigned long)GetCurrentThreadId());

    // x64: frame pointer is not needed to walk the stack.
    CONTEXT ctx = *info->ContextRecord;
    STACKFRAME64 frame{};
    frame.AddrPC.Offset    = ctx.Rip;
    frame.AddrPC.Mode      = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp;
    frame.AddrStack.Mode   = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrFrame.Mode   = AddrModeFlat;

    char sym_buf[sizeof(SYMBOL_INFO) + 512]{};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(sym_buf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen   = 512;

    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);

    for (int i = 0; i < 48; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &frame, &ctx,
                         nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
            break;
        if (frame.AddrPC.Offset == 0) break;

        DWORD64 disp = 0;
        const char* name = "?";
        if (SymFromAddr(proc, frame.AddrPC.Offset, &disp, sym)) name = sym->Name;
        DWORD line_disp = 0;
        if (SymGetLineFromAddr64(proc, frame.AddrPC.Offset, &line_disp, &line))
            std::printf("  #%02d %p %s +0x%llx (%s:%lu)\n", i,
                        (void*)frame.AddrPC.Offset, name,
                        (unsigned long long)disp, line.FileName, line.LineNumber);
        else
            std::printf("  #%02d %p %s +0x%llx\n", i, (void*)frame.AddrPC.Offset,
                        name, (unsigned long long)disp);
        std::fflush(stdout);
    }
    std::fflush(stdout);
    std::printf("=== end stack\n");
    std::fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}

struct CrashTrap {
    CrashTrap()  { SetUnhandledExceptionFilter(print_crash_stack); }
};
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

std::int64_t stock_on_hand(DatabaseManager& db, const char* sku) {
    return db.scalar_int(std::string(
        "SELECT b.quantity_on_hand FROM inventory_balances b "
        "JOIN products p ON p.id = b.product_id "
        "WHERE p.sku = '") + sku + "' AND b.location_id = "
        "(SELECT id FROM locations WHERE name = 'Main')");
}

std::int64_t active_flag(DatabaseManager& db, const char* table, std::int64_t id) {
    return db.scalar_int(std::string("SELECT is_active FROM ") + table +
                         " WHERE id = " + std::to_string(id));
}

// Records calls to one dialog's answer hook and answers with a fixed bool.
struct Stub {
    bool        answer = false;
    int         calls  = 0;
    std::string seen_detail;
};

} // namespace

int main() {
    CrashTrap trap;
    try {
        std::printf("\n-- Stage 19a: Apply adjustment per-dialog confirm --\n");
        const std::string db_path = "tests/stage25_confirmations.db";
        remove_db(db_path);

        DatabaseManager db(db_path);
        db.applySchemaFile("schema.sql");
        Migrator(db).apply_pending();

        App app(db);
        app.test_sign_in("admin", "1234");
        if (app.pin_change_required_for_test()) {   // B4: forced re-PIN
            app.test_pin_assign("1234", "8461", "8461");
            app.change_own_pin_for_test();
        }
        check(app.is_manager_for_test(), "a Manager is signed in");

        const std::int64_t actor =
            db.scalar_int("SELECT id FROM users WHERE username = 'admin'");
        const std::int64_t coffee =
            db.scalar_int("SELECT id FROM products WHERE sku = 'SKU-001'");

        // ---- 1. No: the confirm is asked, nothing is written ----------------
        Stub no;
        app.set_adjust_answer_for_test([&no](ConfirmDialog& d) {
            ++no.calls;
            no.seen_detail = d.detail();
            d.cancel();
            return no.answer;
        });
        app.test_select_stock(coffee);
        app.test_set_adjustment("+5", 0, "GRN-19A");
        app.request_adjustment_confirmation();
        app.draw_confirmations_for_test();
        check(no.calls == 1, "Apply adjustment No: the confirm is answered exactly once");
        check(no.seen_detail.find("SKU-001") != std::string::npos &&
                  no.seen_detail.find("+5") != std::string::npos &&
                  no.seen_detail.find("RESTOCK") != std::string::npos,
              "Apply adjustment: the confirm names the product, delta and reason");
        check(stock_on_hand(db, "SKU-001") == 100,
              "Apply adjustment No: apply_adjustment did not run");

        // ---- 2. Yes: applied exactly once -----------------------------------
        Stub yes;
        yes.answer = true;
        app.set_adjust_answer_for_test([&yes](ConfirmDialog& d) {
            ++yes.calls;
            d.cancel();
            return yes.answer;
        });
        app.test_set_adjustment("+5", 0, "GRN-19A");
        app.request_adjustment_confirmation();
        app.draw_confirmations_for_test();
        check(yes.calls == 1, "Apply adjustment Yes: the confirm is answered exactly once");
        check(stock_on_hand(db, "SKU-001") == 105,
              "Apply adjustment Yes: apply_adjustment ran once");

        // ---- 4. A selection change behind the modal cannot retarget the write
        const std::int64_t bread =
            db.scalar_int("SELECT id FROM products WHERE sku = 'SKU-002'");
        Stub moved;
        moved.answer = true;
        app.set_adjust_answer_for_test([&moved](ConfirmDialog& d) {
            ++moved.calls;
            d.cancel();
            return moved.answer;
        });
        app.test_select_stock(bread);
        app.test_set_adjustment("+5", 0, "");
        app.request_adjustment_confirmation();   // captures bread
        app.test_select_stock(coffee);           // move away behind the modal
        app.draw_confirmations_for_test();
        check(stock_on_hand(db, "SKU-002") == 105 && stock_on_hand(db, "SKU-001") == 105,
              "Apply adjustment: writes the product captured at open, not the selection");

        // ---- 5. Activate opens no dialog -------------------------------------
        UserRepository users(db);
        const std::int64_t other = users.create_user(actor, "cashier3", "2718", "Cashier");
        app.clear_adjust_answer_for_test();      // back to production draw()
        app.set_product_active_for_test(bread, true);
        app.set_category_active_for_test(
            db.scalar_int("SELECT id FROM categories WHERE name = 'Beverages'"), true);
        app.set_supplier_active_for_test(
            db.scalar_int("SELECT supplier_id FROM products WHERE sku = 'SKU-001'"), true);
        app.set_user_active_for_test(other, true);
        app.draw_confirmations_for_test();
        check(!app.adjust_confirm_open_for_test() && !app.deactivate_confirm_open_for_test(),
              "activate product/category/supplier/user: zero dialogs opened");
        check(active_flag(db, "products", bread) == 1 && active_flag(db, "users", other) == 1,
              "activate: set_*_active(.., true) ran");

        // ---- 6. Seam regression: two dialogs, only the first stubbed ---------
        // The second dialog is NOT stubbed, so it would fall through to the real
        // draw(). draw_confirmations renders every dialog, so with no ImGui
        // context that path would fault in IsPopupOpen before ever reaching the
        // second dialog. A headless harness therefore gives the test its own
        // ImGui context and keeps the second dialog closed (its answer returns
        // false) -- what we are proving is that the per-dialog stub fires for the
        // first dialog only, not that an unstubbed dialog can be opened headless.
        //
        // Here: dialog 1 (adjust) is stubbed to answer Yes; dialog 2 (shared
        // deactivate) is opened and answered No by a *separate* stub, so if the
        // seam leaked the global hook the first answer would have applied to both.
        Stub only_adjust;
        only_adjust.answer = true;
        app.set_adjust_answer_for_test([&only_adjust](ConfirmDialog& d) {
            ++only_adjust.calls;
            d.cancel();
            return only_adjust.answer;
        });
        const std::int64_t before_seam = stock_on_hand(db, "SKU-001");
        app.test_select_stock(coffee);
        app.test_set_adjustment("+1", 0, "");
        app.request_adjustment_confirmation();                 // dialog 1 (answers Yes)
        Stub second;
        second.answer = false;                                // dialog 2 answers No
        app.set_deactivate_answer_for_test([&second](ConfirmDialog& d) {
            ++second.calls;
            d.cancel();
            return second.answer;
        });
        app.request_deactivate_for_test(App::DeactivateTarget::Product, bread,
                                        "SKU-002");
        app.draw_confirmations_for_test();
        check(only_adjust.calls == 1, "seam: the stubbed adjust dialog answered exactly once");
        check(second.calls == 1, "seam: the second dialog answered exactly once");
        check(active_flag(db, "products", bread) == 1,
              "seam: the second dialog's No kept bread active (no leak across dialogs)");
        check(stock_on_hand(db, "SKU-001") == before_seam + 1,
              "seam: the first dialog's Yes still wrote the adjustment");

        remove_db(db_path);
        std::printf(g_failures == 0 ? "\nALL STAGE 19a CHECKS PASSED\n"
                                    : "\n%d CHECK(S) FAILED\n",
                    g_failures);
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::printf("FAIL : unexpected exception: %s\n", ex.what());
        std::printf("\n%d CHECK(S) FAILED\n", g_failures + 1);
        return 1;
    }
}
