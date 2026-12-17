// Stage 20 Phase 2 — the 18-step acceptance run.
//
// Loads the hand-checked catalog (catalog-normalization.md) into a fresh
// scratch DB through the normal repositories, asserts the baseline, runs the
// 18 steps, and after every stock-or-money step checks the ledger:
//   balance_after - balance_baseline == SUM(movements created during the run)
//
// Run from the repository root:
//   out\build\x64-debug\stage32_acceptance_run.exe
//
// Prints one line per step and writes tests/acceptance_run_table.csv.
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

#include "core/BusinessDay.h"
#include "core/ElectricalProduct.h"
#include "db/CategoryRepository.h"
#include "db/CustomerRepository.h"
#include "db/DatabaseManager.h"
#include "db/ExpenseRepository.h"
#include "db/LocationRepository.h"
#include "db/Migration.h"
#include "db/ProductRepository.h"
#include "db/PurchaseOrderRepository.h"
#include "db/ReportsRepository.h"
#include "db/SalesRepository.h"
#include "db/Stmt.h"
#include "db/SupplierBillRepository.h"
#include "db/SupplierRepository.h"
#include "db/TransferRepository.h"
#include "db/UserRepository.h"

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
    }
    std::fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}
struct CrashTrap { CrashTrap() { SetUnhandledExceptionFilter(print_crash_stack); } };
#else
struct CrashTrap {};
#endif

int g_failures = 0;
int g_step_no = 0;

void step(const std::string& name, const std::string& result) {
    std::printf("%2d  %-62s %s\n", ++g_step_no, name.c_str(), result.c_str());
    std::fflush(stdout);
}

bool check(bool cond, const std::string& name, const std::string& expected,
           const std::string& actual) {
    if (cond) { step(name, "PASS"); return true; }
    ++g_failures;
    step(name, "FAIL (expected " + expected + ", actual " + actual + ")");
    return false;
}

void skip(const std::string& name, const std::string& why) { step(name, "SKIPPED (" + why + ")"); }

void remove_db(const std::string& p) {
    std::remove(p.c_str());
    std::remove((p + "-wal").c_str());
    std::remove((p + "-shm").c_str());
}

struct Cat {
    const char* sku;
    const char* name;
    std::int64_t qty;
    const char* unit;
    std::int64_t bp;
    std::int64_t sp;
    const char* barcode;   // "" = no barcode
    std::int64_t tax;
};
const Cat kCatalog[] = {
    {"CABLE-15-ROLL","1.5mm2 single cable (roll)",18,"ROLL",2500,3800,"POS-CABLE-15-ROLL",1600},
    {"CABLE-25-ROLL","2.5mm2 single cable (roll)",13,"ROLL",4500,5800,"POS-CABLE-25-ROLL",1600},
    {"CABLE-40","4.0mm2 single cable Tronic R",1,"ROLL",7500,10500,"POS-CABLE-40",1600},
    {"CABLE-60-ASL","6.0mm2 single cable ASL R/B/G",2,"ROLL",10000,16200,"POS-CABLE-60-ASL",1600},
    {"CABLE-100-LOOSE-M","10.0mm2 single cable loose",6,"METER",150,300,"POS-CABLE-100-LOOSE-M",1600},
    {"CABLE-15TE","1.5mm2 T&E cable Tronic",2,"ROLL",10555,11500,"POS-CABLE-15TE",1600},
    {"CABLE-15TWE","1.5mm2 twin with earth cable",2,"ROLL",10555,11800,"POS-CABLE-15TWE",1600},
    {"CABLE-25TE","2.5mm2 T&E cable Tronic",1,"ROLL",16490,18000,"POS-CABLE-25TE",1600},
    {"CABLE-25-LOOSE-M","2.5mm2 single cable R/B loose",120,"METER",35,70,"POS-CABLE-25-LOOSE-M",1600},
    {"CABLE-15TWE-M","1.5mm2 twin cable ASL",14,"METER",60,130,"POS-CABLE-15TWE-M",1600},
    {"CABLE-15-TRONIC-M","1.5mm2 single Tronic cable",17,"METER",60,130,"POS-CABLE-15-TRONIC-M",1600},
    {"CABLE-25TWE-M","2.5mm2 twin earth",13,"METER",100,200,"POS-CABLE-25TWE-M",1600},
    {"TAPE-BIG","Insulation tapes (Black) big",47,"PCS",50,120,"POS-TAPE-BIG",0},
    {"TAPE-SMALL","Insulation tapes small B/R/W",60,"PCS",50,60,"POS-TAPE-SMALL",1600},
    {"BULB-SW-B22","Bulb LED Tronic S/W B22",50,"PCS",74,100,"POS-BULB-SW-B22",1600},
    {"BULB-DL-E27","Bulb LED Tronic D/L E27",20,"PCS",74,100,"POS-BULB-DL-E27",1600},
    {"BULB-DL-7W-B22","Bulb LED Tronic D/L 7W B22",30,"PCS",75,120,"POS-BULB-DL-7W-B22",1600},
    {"BULB-DL-12W-B22","Bulb LED Tronic D/L 12W B22",20,"PCS",92,150,"POS-BULB-DL-12W-B22",1600},
    {"BULB-WW-12W-B22","Bulb LED Tronic W/W 12W B22",10,"PCS",92,150,"POS-BULB-WW-12W-B22",1600},
    {"BULB-GU10","Bulb LED Tronic GU10",10,"PCS",143,200,"POS-BULB-GU10",1600},
    {"DP-63A","Double pole 63A",6,"PCS",390,580,"POS-DP-63A",1600},
    {"DP-DK","Double poles DK line",18,"PCS",150,300,"POS-DP-DK",1600},
    {"DP-KP","Double poles K.P.",24,"PCS",150,300,"POS-DP-KP",1600},
    {"TUBE-4FT","Tubes LED 4ft glass tronic",25,"PCS",167,200,"POS-TUBE-4FT",1600},
    {"FRIDGE-GUARD","Fridge guard 13A tronic",3,"PCS",940,1500,"POS-FRIDGE-GUARD",1600},
    {"AVS-3PH","AVS 3-phase Sollatek",1,"PCS",5000,15000,"POS-AVS-3PH",1600},
    {"AVS-30A","AVS 30A Sollatek",5,"PCS",1700,2000,"POS-AVS-30A",1600},
    {"SOCKET-METAL","Twin sockets metallic",15,"PCS",490,700,"POS-SOCKET-METAL",1600},
    {"SOCKET-PM13A","Twin sockets Powermax 13A",50,"PCS",260,300,"POS-SOCKET-PM13A",1600},
    {"BULK-15W-OVAL","Bulkhead 15W oval Vellmax",20,"PCS",280,380,"POS-BULK-15W-OVAL",1600},
    {"BULK-15W-ROUND","Bulkhead 15W LED round",20,"PCS",200,380,"POS-BULK-15W-ROUND",1600},
    {"BULK-20W-OVAL","Bulkhead LED 20W oval Afri",20,"PCS",250,400,"POS-BULK-20W-OVAL",1600},
    {"BULK-20W-ROUND","Bulkhead LED 20W round",10,"PCS",250,400,"POS-BULK-20W-ROUND",1600},
    {"FIX-4FT","Fixture LED 4ft",32,"PCS",280,400,"POS-FIX-4FT",1600},
    {"FLOOD-200W","Floodlight 200W Vellmax",2,"PCS",2400,3000,"POS-FLOOD-200W",1600},
    {"PANEL-6W","Panel light 6W recess D/L Vell",10,"PCS",180,300,"POS-PANEL-6W",1600},
    {"PANEL-18W","Panel light 18W recess D/L Vell",10,"PCS",330,500,"POS-PANEL-18W",1600},
    {"PANEL-15W-WW","Panel light 15W recess W/W",10,"PCS",250,400,"POS-PANEL-15W-WW",1600},
    {"SHOWER-INST","Horizon instant showers",28,"PCS",830,1200,"POS-SHOWER-INST",1600},
    {"SHOWER-HEAD","Showerhead Horizon",1,"PCS",700,1100,"POS-SHOWER-HEAD",1600},
    {"EXT-4WAY","Powerking 4-way ext.",10,"PCS",180,300,"POS-EXT-4WAY",1600},
    {"SOCKET-IND32","Industrial socket 32A 3-pin",10,"PCS",350,500,"POS-SOCKET-IND32",1600},
    {"MCB-20A","MCB Tronic 20A",12,"PCS",150,200,"POS-MCB-20A",1600},
    {"DP-USA-PM","DP switch USA Powermax",10,"PCS",350,600,"POS-DP-USA-PM",1600},
    {"SHOWERHEAD-ENAB","Enabrass showerheads",2,"PCS",2250,2500,"POS-SHOWERHEAD-ENAB",1600},
    {"CUT-SINGLE","Single cutouts",32,"PCS",100,800,"",1600},
    {"CUT-TWIN","Twin cutout (Indocasan)",1,"PCS",300,1500,"POS-CUT-TWIN",1600},
    {"BLADES-LOREN","Elements Lorenzetti blades",10,"PCS",250,500,"POS-BLADES-LOREN",1600},
    {"GATE-LED","Gate lights (Straight) glass",4,"PCS",850,1000,"",1600},
    {"BAT-AAA","Eveready AAA",20,"PACK",54,70,"POS-BAT-AAA",0},
};
constexpr int kCatCount = sizeof(kCatalog) / sizeof(kCatalog[0]);

// --- ledger reconciliation ------------------------------------------------
// balance_after - baseline == sum(movements created in this run). Movement ids
// above `first_movement_id` were created by the run (seeded stock has none).
std::int64_t g_first_movement = 0;

bool ledger_ok(DatabaseManager& db, const std::string& label, std::int64_t* drift_out) {
    // Collect the seeded opening quantity per SKU, then compare each balance row
    // to opening + movements created in this run.
    std::map<std::string, std::int64_t> opening;
    for (const auto& c : kCatalog) opening[c.sku] = c.qty;

    Stmt q(db,
        "SELECT p.sku, b.location_id, b.quantity_on_hand, "
        "       COALESCE((SELECT SUM(m.delta) FROM stock_movements m "
        "                 WHERE m.product_id = b.product_id AND m.location_id = b.location_id "
        "                   AND m.id > ?1), 0), "
        "       (SELECT id FROM locations WHERE name = 'Main') "
        "FROM inventory_balances b JOIN products p ON p.id = b.product_id "
        "WHERE p.is_active = 1");
    q.bind(1, g_first_movement);
    std::int64_t drift = 0;
    std::string where;
    while (q.step()) {
        const std::string sku = q.col_text(0);
        const std::int64_t loc = q.col_i64(1);
        const std::int64_t bal = q.col_i64(2), mv = q.col_i64(3);
        const std::int64_t main_id_row = q.col_i64(4);
        // Opening stock is written at Main only (create_electrical), so a balance
        // row at another location starts from 0, not from the catalogue quantity.
        const std::int64_t base =
            (loc == main_id_row && opening.count(sku)) ? opening[sku] : 0;
        const std::int64_t d = (bal - base) - mv;
        if (d != 0) { drift += d; where += " " + sku + "(d=" + std::to_string(d) + ")"; }
    }
    if (drift_out) *drift_out = drift;
    if (drift != 0) std::printf("     LEDGER DRIFT after %s:%s\n", label.c_str(), where.c_str());
    return drift == 0;
}

// Units of the run's catalogue only: the sample seed (SKU-0xx) is deactivated
// before the run, and a deactivated demo product is not part of the world.
std::int64_t total_units(DatabaseManager& db) {
    return db.scalar_int("SELECT COALESCE(SUM(b.quantity_on_hand),0) FROM inventory_balances b "
                         "JOIN products p ON p.id = b.product_id WHERE p.is_active = 1");
}

std::int64_t stock_at(DatabaseManager& db, const char* sku, std::int64_t location) {
    return db.scalar_int("SELECT COALESCE(quantity_on_hand,0) FROM inventory_balances "
                         "WHERE product_id=(SELECT id FROM products WHERE sku='" +
                         std::string(sku) + "') AND location_id=" + std::to_string(location));
}

std::int64_t pid_of(DatabaseManager& db, const char* sku) {
    return db.scalar_int("SELECT id FROM products WHERE sku='" + std::string(sku) + "'");
}

// A supplier for the PO and bill steps, created through the repository.
std::int64_t make_supplier(DatabaseManager& db, std::int64_t actor) {
    SupplierRepository suppliers(db);
    SupplierInput in;
    in.name = "Acceptance Supplier";
    return suppliers.create(actor, in);
}

std::string err_of(const std::function<void()>& f) {
    try { f(); return {}; } catch (const std::exception& e) { return e.what(); }
}

} // namespace

int main() {
    CrashTrap trap;
    std::printf("\n== Stage 20 acceptance run: 18 steps ==\n\n");
    const std::string db_path = "tests/acceptance_run.db";
    remove_db(db_path);

    DatabaseManager db(db_path);
    db.applySchemaFile("schema.sql");
    Migrator(db).apply_pending();

    // Users: admin (cleared for the scratch DB only) + a Cashier via the repo.
    db.exec("UPDATE users SET must_change_pin = 0 WHERE username='admin'");
    UserRepository users(db);
    const std::int64_t admin = db.scalar_int("SELECT id FROM users WHERE username='admin'");
    const std::int64_t cashier = users.create_user(admin, "cashier", "4321", "Cashier");
    LocationRepository locations(db);
    const std::int64_t main_id = locations.main_location_id();
    db.exec("INSERT OR IGNORE INTO locations (name) VALUES ('Branch')");
    const std::int64_t branch = db.scalar_int("SELECT id FROM locations WHERE name='Branch'");
    // One supplier for the PO and the bill (names are unique).
    const std::int64_t supplier_id = make_supplier(db, admin);

    // Catalog through the repository.
    ProductRepository products(db);
    CategoryRepository categories(db);
    // The sample catalogue (SKU-001..003) is demo seed data with opening balances
    // but no establishing movement; deactivate it so the run's world is exactly
    // the hand-checked catalog (stock_valuation counts active products only).
    for (const char* demo : {"SKU-001", "SKU-002", "SKU-003"}) {
        const auto p = products.find_by_sku(demo);
        if (p) db.exec("UPDATE products SET is_active = 0 WHERE id = " + std::to_string(p->id));
    }
    for (const auto& c : kCatalog) {
        pos::core::ElectricalProductInput in;
        in.sku = c.sku; in.barcode = c.barcode; in.name = c.name;
        in.unit_type = c.unit;
        in.cost_price_cents = c.bp * 100; in.selling_price_cents = c.sp * 100;
        in.tax_rate_bps = c.tax;
        in.reorder_level = std::max<std::int64_t>(1, c.qty / 2);
        products.create_electrical(admin, in, c.qty);
    }
    g_first_movement = db.scalar_int("SELECT COALESCE(MAX(id),0) FROM stock_movements");

    // --- baseline, two ways ------------------------------------------------
    ReportsRepository reports(db);
    const StockValuation val = reports.stock_valuation();
    std::int64_t zero_val = 0, taxed_val = 0;
    for (const auto& c : kCatalog) (c.tax == 0 ? zero_val : taxed_val) += c.qty * c.bp * 100;
    check(val.cost_cents == 35240500, "baseline_inventory_value_is_35240500",
          "35240500", std::to_string(val.cost_cents));
    check(zero_val + taxed_val == 35240500, "baseline_zero_rated_plus_taxed_equals_total",
          "35240500", std::to_string(zero_val) + "+" + std::to_string(taxed_val));
    check(total_units(db) == 877, "baseline_total_units_is_877", "877",
          std::to_string(total_units(db)));

    SalesRepository sales(db);
    const std::int64_t sku_count = db.scalar_int("SELECT COUNT(*) FROM products");
    if (sku_count != kCatCount) std::printf("     WARNING: %lld products, catalog has %d\n",
                                            (long long)sku_count, kCatCount);

    // helper: ring a cash sale and return the output
    auto ring = [&](std::int64_t who, const std::vector<std::pair<const char*, std::int64_t>>& lines,
                    std::int64_t discount, std::int64_t tendered) -> SaleOutput {
        SaleInput in;
        in.cashier_id = who; in.tender_type = "CASH"; in.tendered_amount = tendered;
        in.discount_total = discount; in.location_id = main_id;
        for (auto& l : lines) in.lines.push_back({pid_of(db, l.first), l.second});
        return sales.record_sale(in);
    };

    // --- the 18 steps -------------------------------------------------------
    std::int64_t sale_a = 0;
    {
        const SaleOutput out = ring(cashier, {{"BULB-SW-B22", 3}}, 0, 50000);
        sale_a = out.sale_id;
        check(out.subtotal == 30000 && out.tax_total == 4800 && out.grand_total == 34800 &&
                  out.change_due == 15200,
              "sale_a_bar_coded_16pct_30000_4800_34800_change_15200",
              "30000/4800/34800/15200",
              std::to_string(out.subtotal) + "/" + std::to_string(out.tax_total) + "/" +
                  std::to_string(out.grand_total) + "/" + std::to_string(out.change_due));
        check(ledger_ok(db, "step 1", nullptr), "ledger_balanced_after_step_1", "no drift", "drift");
    }
    {
        const SaleOutput out = ring(cashier, {{"BULB-SW-B22", 2}, {"TAPE-BIG", 1}}, 0, 40000);
        check(out.subtotal == 32000 && out.tax_total == 3200 && out.grand_total == 35200,
              "sale_b_taxed_plus_zero_rated_tape_32000_3200_35200", "32000/3200/35200",
              std::to_string(out.subtotal) + "/" + std::to_string(out.tax_total) + "/" +
                  std::to_string(out.grand_total));
        check(ledger_ok(db, "step 2", nullptr), "ledger_balanced_after_step_2", "no drift", "drift");
    }
    {
        const SaleOutput out = ring(cashier, {{"FLOOD-200W", 1}}, 20000, 350000);
        check(out.subtotal == 300000 && out.discount_total == 20000 && out.tax_total == 44800 &&
                  out.grand_total == 324800 && out.change_due == 25200,
              "sale_c_discount_20000_on_300000_300000_20000_44800_324800_change_25200",
              "300000/20000/44800/324800/25200",
              std::to_string(out.subtotal) + "/" + std::to_string(out.discount_total) + "/" +
                  std::to_string(out.tax_total) + "/" + std::to_string(out.grand_total) + "/" +
                  std::to_string(out.change_due));
        check(ledger_ok(db, "step 3", nullptr), "ledger_balanced_after_step_3", "no drift", "drift");
    }
    {
        const auto found = products.find_by_barcode("POS-BULB-GU10");
        check(found.has_value() && found->sku == "BULB-GU10",
              "barcode_lookup_finds_bulb_gu10", "BULB-GU10",
              found ? found->sku : std::string("none"));
        const auto nocode = products.find_by_barcode("POS-CUT-SINGLE");
        check(!nocode.has_value(), "no_barcode_product_is_not_findable_by_pos_code",
              "none", nocode ? nocode->sku : std::string("none"));
        const auto search = products.search("Lorenzetti");
        check(search.size() == 1 && search[0].sku == "BLADES-LOREN",
              "name_search_finds_lorenzetti_blades", "BLADES-LOREN",
              search.empty() ? std::string("none") : search[0].sku);
    }
    {
        // step 5 is the discounted basket (c) above; re-assert its tax allocation
        // explicitly: the discount is applied to the line before tax.
        const SaleOutput out = ring(cashier, {{"FLOOD-200W", 1}}, 20000, 324800);
        check(out.tax_total == 44800 && out.change_due == 0,
              "discount_taxed_after_allocating_the_discount_to_the_line", "44800/0",
              std::to_string(out.tax_total) + "/" + std::to_string(out.change_due));
        check(ledger_ok(db, "step 5", nullptr), "ledger_balanced_after_step_5", "no drift", "drift");
    }

    // customers for credit steps
    CustomerRepository customers(db);
    CustomerInput cust;
    cust.name = "Acc Customer"; cust.phone = "0700000000";
    cust.credit_limit_cents = 50000;   // 500.00
    const std::int64_t customer = customers.create(admin, cust);

    {
        // step 6: credit within limit on the zero-rated battery line
        // (customer limit 500.00; this sale is 140.00)
        SaleInput in;
        // An on-account sale still keeps tender_type CASH and the repo requires
        // the tendered amount to cover the total; 14000 grand, so tender 14000.
        in.cashier_id = cashier; in.tender_type = "CASH"; in.tendered_amount = 14000;
        in.location_id = main_id; in.credit_customer_id = customer;
        in.lines.push_back({pid_of(db, "BAT-AAA"), 2});   // 2 x 7000 = 14000, 0% tax
        const SaleOutput out = sales.record_sale(in);
        check(out.grand_total == 14000, "credit_sale_within_limit_on_zero_rated_line_is_14000",
              "14000", std::to_string(out.grand_total));
        const auto bal = customers.find_by_id(customer);
        check(bal && bal->balance_cents == 14000, "credit_sale_posts_ledger_charge_of_14000",
              "14000", bal ? std::to_string(bal->balance_cents) : std::string("?"));
        check(ledger_ok(db, "step 6", nullptr), "ledger_balanced_after_step_6", "no drift", "drift");
    }
    {
        // step 7: credit over limit is rejected
        SaleInput in;
        // The credit limit is the thing under test, so use stock that can cover
        //   the sale (rejected for the limit, not for stock): 13 x CABLE-25-ROLL
        //   at SP 580000 = 7540000 + 16% = 8746400 > 50000 limit, 13 are stocked.
        //   (Single expensive lines like 1 x AVS-3PH = 1740000 also exceed the
        //   50000 limit, but cheap low-stock lines get rejected for stock first.)
        in.cashier_id = cashier; in.tender_type = "CASH"; in.tendered_amount = 8746400;
        in.location_id = main_id; in.credit_customer_id = customer;
        in.lines.push_back({pid_of(db, "CABLE-25-ROLL"), 13});   // 8746400 > limit 50000
        const std::string e = err_of([&] { sales.record_sale(in); });
        check(!e.empty(), "credit_sale_over_limit_is_rejected", "an error", "no error");
        check(!e.empty() && e.find("credit") != std::string::npos,
              "credit_over_limit_error_mentions_credit", "mentions credit", e);
        check(ledger_ok(db, "step 7", nullptr), "ledger_balanced_after_rejected_credit", "no drift",
              "drift");
    }
    {
        // step 8: void the step-1 bar-coded sale, stock returns to Main
        const std::int64_t before = stock_at(db, "BULB-SW-B22", main_id);
        sales.void_sale(sale_a, admin, "acceptance run: void test");
        const std::int64_t after = stock_at(db, "BULB-SW-B22", main_id);
        check(after == before + 3, "void_restores_3_units_to_the_sale_location", "+3",
              std::to_string(after - before));
        check(ledger_ok(db, "step 8", nullptr), "ledger_balanced_after_void", "no drift", "drift");
    }
    {
        // step 9: manager damage adjustment on TAPE-BIG (the 0% fixture row)
        const std::int64_t before = stock_at(db, "TAPE-BIG", main_id);
        products.adjust_stock(pid_of(db, "TAPE-BIG"), -1, "DAMAGE", "acceptance", admin, main_id);
        check(stock_at(db, "TAPE-BIG", main_id) == before - 1,
              "damage_adjustment_reduces_tape_big_by_1", "-1", "-" + std::to_string(before - stock_at(db, "TAPE-BIG", main_id)));
        check(ledger_ok(db, "step 9", nullptr), "ledger_balanced_after_damage_adjustment", "no drift",
              "drift");
    }
    {
        // step 10: transfer the highest-cost product (CABLE-25TE, 16490) to Branch
        const std::int64_t units_before = total_units(db);
        const std::int64_t value_before = reports.stock_valuation().cost_cents;
        TransferRepository transfers(db);
        transfers.create_transfer(admin, main_id, branch,
                                  {{pid_of(db, "CABLE-25TE"), 1}}, "ACC-TRF-1");
        check(total_units(db) == units_before, "transfer_preserves_total_units", "same",
              std::to_string(total_units(db) - units_before));
        check(stock_at(db, "CABLE-25TE", branch) == 1, "transfer_arrives_at_branch", "1",
              std::to_string(stock_at(db, "CABLE-25TE", branch)));
        check(reports.stock_valuation().cost_cents == value_before,
              "transfer_is_valuation_neutral", "same",
              std::to_string(reports.stock_valuation().cost_cents - value_before));
        check(ledger_ok(db, "step 10", nullptr), "ledger_balanced_after_transfer", "no drift",
              "drift");
    }
    {
        // step 11: PO for a NEW sku, receive at Main
        pos::core::ElectricalProductInput newp;
        newp.sku = "ACC-PO-1"; newp.name = "PO test item"; newp.unit_type = "PCS";
        newp.cost_price_cents = 1000; newp.selling_price_cents = 1500;
        newp.tax_rate_bps = 1600; newp.reorder_level = 1;
        const std::int64_t new_id = products.create_electrical(admin, newp, 0);
        PurchaseOrderRepository pos(db);
        const std::int64_t po = pos.create(admin, supplier_id,
                                           {{new_id, 4, 1000}}, "ACC-PO-REF");
        pos.send(admin, po);
        pos.receive(admin, po, main_id);
        check(stock_at(db, "ACC-PO-1", main_id) == 4, "po_receive_adds_4_units_at_main", "4",
              std::to_string(stock_at(db, "ACC-PO-1", main_id)));
        check(ledger_ok(db, "step 11", nullptr), "ledger_balanced_after_po_receive", "no drift",
              "drift");
    }
    std::int64_t bill = 0, bill_pay = 0;
    {
        // step 12: supplier bill 100000, pay 40000, partial
        SupplierBillRepository bills(db);
        SupplierBillInput b;
        b.supplier_id = supplier_id;
        b.reference = "ACC-BILL-1"; b.bill_date = "2026-12-13";
        b.total_amount_cents = 100000;
        bill = bills.create(admin, b);
        bills.pay(admin, bill, 40000, "CASH", "ACC-PAY-1");
        const auto found = bills.find_by_id(bill);
        check(found && found->balance_due_cents == 60000, "supplier_bill_partial_payment_leaves_60000",
              "60000", found ? std::to_string(found->balance_due_cents) : std::string("?"));
        bill_pay = found->payment_rows.empty() ? 0 : found->payment_rows[0].id;
    }
    {
        // step 13: reverse 20000 of the bill payment (cap respected). Use the
        // bill repository's own reversal, which is the path the UI uses.
        SupplierBillRepository bills(db);
        bills.reverse_payment(admin, bill_pay, 20000, "acceptance partial");
        const auto found = bills.find_by_id(bill);
        check(found && found->balance_due_cents == 80000,
              "supplier_bill_partial_reversal_restores_20000_to_80000", "80000",
              found ? std::to_string(found->balance_due_cents) : std::string("?"));
        const std::string e = err_of([&] {
            bills.reverse_payment(admin, bill_pay, 20001, "over");
        });
        check(e.find("over-reverse") != std::string::npos,
              "supplier_bill_over_reverse_is_capped", "over-reverse rejected", e);
    }
    std::int64_t expense = 0;
    {
        // step 14: expense record on the business day
        ExpenseRepository expenses(db);
        ExpenseInput x;
        x.category = "Rent"; x.title = "Acceptance rent"; x.amount_cents = 10000;
        x.method = "CASH"; x.expense_date = pos::core::today_business_date("");
        expense = expenses.record(admin, x);
        char today[16];
        std::snprintf(today, sizeof today, "%s", pos::core::today_business_date("").c_str());
        check(expenses.total_cents(today, today) == 10000,
              "expense_record_shows_10000_on_the_business_day", "10000",
              std::to_string(expenses.total_cents(today, today)));
    }
    {
        // step 15: expense reversal nets it out
        ExpenseRepository expenses(db);
        expenses.reverse_expense(expense, 10000, "acceptance reversal", admin);
        char today[16];
        std::snprintf(today, sizeof today, "%s", pos::core::today_business_date("").c_str());
        check(expenses.total_cents(today, today) == 0,
              "expense_reversal_nets_the_total_to_0", "0",
              std::to_string(expenses.total_cents(today, today)));
    }
    {
        // step 16: customer payment on the credit account
        // The balance is the step-6 charge (14000): the over-limit sale was
        // rejected and wrote no ledger row (checked in step 7).
        CustomerRepository c(db);
        c.record_payment(admin, customer, 14000, "CASH", "ACC-CUST-PAY");
        const auto bal = c.find_by_id(customer);
        check(bal && bal->balance_cents == 0, "customer_payment_clears_the_14000_balance", "0",
              bal ? std::to_string(bal->balance_cents) : std::string("?"));
    }
    {
        // step 17: reports reconcile over the run's day
        const std::string today = pos::core::today_business_date("");
        const DayReceipts dr = reports.day_receipts(today);
        const DailySummary ds = reports.daily_summary(today);
        // Cash receipts: sale A (34800, then voided), B (35200), C (324800), step 5 (324800)
        // minus the voided A and its payment row; the credit sale wrote no payment.
        // 35200 + 324800 + 324800 = 684800.
        // 684,800 from the three completed cash sales + 14000 standalone from the
        // customer payment (step 16 writes an inbound payments row).
        check(dr.gross_cents == 698800, "day_receipts_are_698800_including_customer_payment", "698800",
              std::to_string(dr.gross_cents));
        // Sales gross includes the credit sale (14000): B 35200 + C 324800 + step5 324800
        // + credit 14000 = 698,800. Credit is a sale, not a cash receipt -- so the
        // gross equals day_receipts here only because the customer payment also
        // adds 14000 standalone. Both figures are 698,800 for different reasons.
        check(ds.gross_sales_cents == 698800, "day_sales_gross_includes_credit_sale_698800", "698800",
              std::to_string(ds.gross_sales_cents));
        const std::int64_t sum_per_cashier = [&] {
            std::int64_t s = 0;
            for (const auto& r : reports.per_cashier_range(today, today)) s += r.net_cents;
            return s;
        }();
        check(sum_per_cashier == dr.net_cents, "per_cashier_net_sums_to_day_net", "equal",
              std::to_string(sum_per_cashier) + " vs " + std::to_string(dr.net_cents));
        check(ledger_ok(db, "step 17", nullptr), "ledger_balanced_at_end_of_run", "no drift",
              "drift");
    }
    {
        // step 18: CSV export over the run's day
        std::string error;
        const bool ok = reports.export_daily_csv(pos::core::today_business_date(""),
                                                 "tests/acceptance_run_export.csv", &error);
        check(ok, "csv_export_writes_over_the_run_day", "true", ok ? "true" : error);
    }

    std::printf("\n%d step(s), %d failure(s)\n", g_step_no, g_failures);
    if (g_failures == 0) std::printf("ALL 18-STEP ACCEPTANCE CHECKS PASSED\n");
    return g_failures == 0 ? 0 : 1;
}
