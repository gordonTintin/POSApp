# POSApp

Offline-first Windows point-of-sale desktop application.

- **C++17**, **SQLite3** local ledger, **SDL2 + OpenGL3 + Dear ImGui** UI
- **nlohmann/json** outbox payloads for future cloud sync
- **Integer minor-unit money** end-to-end (no floating point in the ledger)
- **ACID checkout/void** (`BEGIN IMMEDIATE`, RAII rollback)
- **Server-side price trust** (client prices/tax are overwritten from `products`)
- **ESC/POS + plain-text receipts** (raw spooler delivery; **not yet tested on a physical printer — see TODO**)
- **Read-only Python analytics** (`mode=ro`, never locks the live DB)

---

## Verified — and what is still open

**Verified** (Debug + Release, 0 warnings, frozen binary at tip `5ffe1d5`):

- **33/33** CTest suite, including the three-timezone business-day proof
  (EAT, `TZ=Pacific/Honolulu`, `TZ=Asia/Tokyo`).
- **41-check acceptance run** (`stage32_acceptance_run`): an 18-step scripted
  trading day against a 50-product catalog (877 units) — sales with per-line
  tax and discounts, credit, transfers, purchase orders, supplier bills,
  reversals and settlements — 0 failures.
- **PDF receipt** rendered and compared field-by-field against the ESC/POS
  output (`stage35_pdf_receipt`), plus the ESC/POS file fallback chain.
- **Business-day boundary** in the configured timezone, not UTC
  (`stage31_business_day`).
- **Layout**: 20 pages, no page scroll, at 1280×720 / 1280×800 / 1024×720 /
  1600×900 / 2560×1440 at DPI scales 1.0 and 1.5.

**Open / deferred** (nothing below is claimed to work):

- **Paper printer untested (Gate 1 open).** Receipt output is verified as PDF
  and ESC/POS file fallback; the ESC/POS spooler path has only been verified
  to fail cleanly. See the printing TODO below.
- Ten deferred items: B3 fractional units (first post-1.0.0), B2 per-location
  cost, reversal-store unification, C6 multi-location UI, A2 hold/park,
  Option B seam split, C7 stronger hashing, C8 settings audit detail,
  demo-seed removal, category rollup on Dashboard.

---

## Features

| Area | What ships |
|------|------------|
| Auth | PIN login with salted PBKDF2-HMAC-SHA256 hashes, `Cashier` / `Manager` roles, self-service PIN change (My Account) |
| Inventory | Electrical product list (category, spec, unit, price, stock/reorder), category + supplier filters, product create/edit (Manager), stock adjustment |
| Catalog | Dedicated Categories and Suppliers pages with create/edit and activate/deactivate (manager-only, audited) |
| Checkout | Barcode/SKU scan (also matches brand/voltage/wattage), catalog search, cart with unit type, proportional discounts, integer BP tax, cash/card/mobile tender, change due, Print receipt |
| Receipts | PDF receipt (primary, `receipt_pdf_path`) + ESC/POS file fallback (`receipt_path`), plain text shown after checkout, raw spooler delivery to `printer_path` (**paper printer untested — see TODO**) |
| Payments | Ledger page: inbound collections, manager-only supplier payments, due-reminder settlements |
| Expenses | Date-range register with category totals and a manager-only record form |
| Due reminders | Customer/supplier credit, overdue sweep, create/edit |
| Customers | Credit accounts: balance, ledger, settlement through payments and reminders |
| Transfers | Stock movements between locations (Main + branch), audited and outboxed |
| Purchase orders | Supplier PO: create, receive (stock in), link to the supplier bill |
| Supplier bills | Bill entry, manager-only supplier payment, outstanding balance |
| Reports | Net revenue, gross profit (sale-time cost), expenses, net after expenses, stock at cost, tender mix, CSV export |
| Bulk import | CSV import of products, categories and suppliers: validated preview, one atomic commit |
| Users | Manager page: create, rename, role change, PIN reset, activate/deactivate |
| Settings | Typed editors for shop details, default tax, receipt header/footer and paths |
| Activity log | Filtered audit trail (date, user, action) |
| My Account / About | Profile + PIN change; version, schema version, DB path and `PRAGMA integrity_check` |
| Sync | Outbox rows for sales, voids, each stock movement, each payment create/delete, keyed by the real ids |
| Analytics | Read-only daily summary, low stock and velocity forecast via `hermes_tools` |

Default manager account: **`admin` / PIN `1234`** — a known default, not a real
credential. The seeded admin is forced to change it on first sign-in
(`must_change_pin`); change it immediately from My Account.

### Pages

The shell is a grouped left rail (`App::draw_nav_rail`); one page renders in the
content region at a time (`App::draw_page`).

| Rail group | Page | File |
|---|---|---|
| Goods | Checkout | `src/ui/pages/checkout_page.cpp` |
| Goods | Electrical Inventory | `src/ui/pages/inventory_page.cpp` |
| Goods | Sales / Void | `src/ui/pages/sales_page.cpp` |
| Catalog | Categories | `src/ui/pages/categories_page.cpp` |
| Catalog | Suppliers | `src/ui/pages/suppliers_page.cpp` |
| Money | Payments | `src/ui/pages/payments_page.cpp` |
| Money | Expenses | `src/ui/pages/expenses_page.cpp` |
| Money | Due Reminders | `src/ui/pages/due_reminders_page.cpp` |
| Money | Customers | `src/ui/pages/customers_page.cpp` |
| Purchasing | Transfers | `src/ui/pages/transfers_page.cpp` |
| Purchasing | Purchase Orders | `src/ui/pages/purchase_orders_page.cpp` |
| Purchasing | Supplier Bills | `src/ui/pages/supplier_bills_page.cpp` |
| Insights | Reports | `src/ui/pages/reports_page.cpp` |
| Insights | Dashboard | `src/ui/pages/dashboard_page.cpp` |
| Admin | User Management (Manager) | `src/ui/pages/users_page.cpp` |
| Admin | Settings (Manager) | `src/ui/pages/settings_page.cpp` |
| Admin | Activity Log (Manager) | `src/ui/pages/activity_log_page.cpp` |
| Admin | Bulk Import (Manager) | `src/ui/pages/bulk_import_page.cpp` |
| Account | My Account / About | `src/ui/pages/account_pages.cpp` |

Modals: product/category/supplier in `catalog_forms.cpp`; payment/expense/due
reminder in `money_forms.cpp`.

### PIN format

- Stored in `users.password_hash` as
  `pbkdf2$sha256$<iterations>$<salt_hex>$<digest_hex>` (`src/core/PinHash.*`).
- **20 000 iterations in a Debug build, 310 000 in Release** (`kPinKdfIterations`,
  chosen by `NDEBUG`). The iteration count is embedded in every hash, so a hash
  made under one build verifies under the other and is never rewritten.
- Legacy raw SHA-256 hex is still accepted and is transparently upgraded to the
  KDF on the user's first successful login. Migration v8 upgrades the untouched
  seeded digest.
- PIN hashes are never written to `audit_logs`, `sync_queue` or any report.

### Keyboard

| Key | Where | Action |
|---|---|---|
| **F1** | Checkout | Complete sale — same guards as the button (non-empty cart, tender covers the total, no dialog open). |
| **F2** | Checkout | Print the last receipt — same action as "Print receipt". |
| **Enter** | Anywhere | **Scanner terminator only.** Enter submits the BarcodeScanner buffer; it is not bound to Complete sale. |

### Manual counter checklist

**"Today" means the business day in the configured timezone (`business_timezone`;
empty = this machine's local timezone), not UTC.** The checklist is signed against
that definition. Set it in Settings to an IANA name (e.g. `Africa/Nairobi`).

After a build, run the executable with a scratch database (any path you like,
e.g. `set POS_DB_PATH=%USERPROFILE%\pos_manual.db`):

- [ ] Login: wrong PIN shows "Sign in failed"; `admin` / `1234` opens the shell with a Manager badge.
- [ ] Barcode/SKU: scan `6291234500011` adds Coffee 250g; `SKU-002` adds Bread; a partial name shows the picker; an unknown code shows "No product found".
- [ ] Cart: `+`/`-` change quantity; Remove deletes a line; Clear empties the cart.
- [ ] Cash: tendered 2000 on a 750 subtotal shows Change due 1250; tendered below total is refused.
- [ ] Complete sale: receipt pane appears **and the grid refreshes**; Dashboard transactions increment.
- [ ] Hotkeys: on Checkout, **F1** completes the sale (does nothing with an empty cart or tendered below the total) and **F2** prints the last receipt, exactly like the buttons.
- [ ] Print: "Print receipt" reports a clear error when `printer_path` is unset (expected without a printer).
- [ ] Void: Sales / Void, reason required, VOIDED badge, stock restored in Inventory, Dashboard net receipts drop.
- [ ] Inventory: filters, LOW badge, manager-only Edit and adjustment; negative stock refused.
- [ ] Dashboard / Reports: Today/Yesterday, tender breakdown, low stock, top sellers; report export writes a CSV.
- [ ] Payments / Expenses / Due reminders: record one of each; reminders show PENDING → OVERDUE after "Mark overdue".
- [ ] Admin (Manager): create a user, reset a PIN, edit a setting, view the activity log, import a small CSV.
- [ ] My Account: change PIN (wrong current PIN refused), re-login with the new PIN.
- [ ] About: integrity check reports "ok".

---

## Prerequisites

- Visual Studio 2022 with the **Desktop development with C++** workload
- **CMake** ≥ 3.21 and **Ninja** (both ship with the VS C++ workload)
- **vcpkg** (the VS-bundled copy works) with a manifest install of `sqlite3`, `nlohmann-json`, `sdl2`
- **Python 3.10+** for the verification script and `hermes_tools` (optional; the native
  C++ test suite needs no Python)
- Network access on first configure (Dear ImGui is fetched via `FetchContent`)

The build must be run from an **x64 Native Tools** environment so `cl.exe`,
`cmake`, and `ninja` are on `PATH`.

> **Do not build from `out\` while Visual Studio is open.** `devenv.exe` holds
> locks on files under `out\` (browse/CMake caches), which makes configure or
> link fail intermittently. Close Visual Studio, or build from an
> **x64 Native Tools Command Prompt**, before running the CLI build below.

---

## Clean-clone build (Visual Studio x64 Native Tools)

Everything needed is pinned in the repo (`vcpkg.json` manifest + ImGui commit),
so a fresh clone needs only a vcpkg checkout:

```bat
rem 1. Clone and bootstrap vcpkg once (skip if %VCPKG_ROOT% already works)
git clone https://github.com/microsoft/vcpkg %USERPROFILE%\vcpkg
%USERPROFILE%\vcpkg\bootstrap-vcpkg.bat

rem 2. Point at vcpkg. CMakeLists.txt reads VCPKG_ROOT at configure time.
set "VCPKG_ROOT=%USERPROFILE%\vcpkg"

rem 3. Open an "x64 Native Tools Command Prompt for VS", then from the repo root:
cd /d <repo-root>
cmake -S . -B out\build\x64-debug -G Ninja ^
  -DCMAKE_BUILD_TYPE=Debug ^
  -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake"

rem 4. Build
cmake --build out\build\x64-debug
```

If `VCPKG_ROOT` is set, the toolchain file is selected automatically and
`-DCMAKE_TOOLCHAIN_FILE=...` is optional — but passing it explicitly is
recommended so a stale CMake cache cannot point at the wrong vcpkg.

### vcpkg and SQLite CMake target names

`CMakeLists.txt` calls `find_package(SQLite3 REQUIRED)` and links
`SQLite3::SQLite3`. Depending on the vcpkg baseline this resolves one of two ways:

| Situation | What provides the target |
|---|---|
| vcpkg provides an `unofficial-sqlite3` config (what this repo's baseline does) | vcpkg's `FindSQLite3` shim exposes `SQLite3::SQLite3` (and `unofficial::sqlite3::sqlite3`) |
| CMake ≥ 3.14 built-in module, or a system SQLite | CMake's `FindSQLite3` defines `SQLite3::SQLite3` |

If you see `Could not find a package configuration file provided by "SQLite3"`,
the triangle mismatch is almost always a **missing or wrong `CMAKE_TOOLCHAIN_FILE`**:
without the vcpkg toolchain, CMake never sees the vcpkg ports. Re-run configure
with `-DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake"`
(and, if it still fails, delete `out\build\x64-debug\CMakeCache.txt` first —
CMake will not change the toolchain of an existing build tree). On first configure
vcpkg builds `sqlite3`, `nlohmann-json` and `sdl2` (a few minutes); later
configures reuse the binary cache and the vendored `.dll`s under
`out\build\x64-debug\vcpkg_installed\...\bin\`.

`vcpkg.json` pins `builtin-baseline`; modern vcpkg refuses to resolve ports
without one. Update it when bumping dependencies:

```bat
git -C "%VCPKG_ROOT%" fetch origin
git -C "%VCPKG_ROOT%" rev-parse HEAD
```

then set that SHA as `builtin-baseline` in `vcpkg.json`.

Dear ImGui is pinned to the **commit** behind tag `v1.91.6`
(`993fa347495860ed44b83574254ef2a317d0c14f`) rather than the tag itself, so a
moved tag cannot change the build.

### Alternative: Visual Studio generator

```bat
cmake -S . -B out\build\vs -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake"
cmake --build out\build\vs --config Debug
```

---

## Run

```bat
out\build\x64-debug\pos_app.exe
```

The app can be started from **any working directory** (Visual Studio debugging
included). At startup it resolves its paths and prints them:

```
POS: database = C:\Users\<you>\AppData\Local\POSApp\pos_data.db
POS: schema   = <repo-root>\out\build\x64-debug\schema.sql
```

- `schema.sql` is copied next to `pos_app.exe` at build time; the resolver also
  checks the working directory, the `out\build\<config>` layout and the
  configured source directory. Override with `POS_SCHEMA_PATH`.
- The database lives in `%LOCALAPPDATA%\POSApp\pos_data.db` so it is stable
  regardless of where the app is launched from. Override with `POS_DB_PATH`.
- Schema application is idempotent, so relaunching never duplicates or
  overwrites seed data.

---

## Tests

### Native smoke test (no Python required)

```bat
out\build\x64-debug\pos_smoke.exe
```

### Stage 1 migration test (schema + legacy upgrade)

```bat
out\build\x64-debug\stage1_migration_test.exe
```

### Stage 2 test (transaction guard + audit/outbox)

```bat
out\build\x64-debug\stage2_audit_outbox_test.exe
```

### Stage 3 test (categories, suppliers, electrical products)

```bat
out\build\x64-debug\stage3_catalog_test.exe
```

### Stage 4 test (payments, expenses, due reminders, users, settings)

```bat
out\build\x64-debug\stage4_finance_admin_test.exe
```

### Stage 5 test (sale/void ↔ domain integration)

```bat
out\build\x64-debug\stage5_sale_integration_test.exe
```

### Stage 10 test (audit reader, PIN KDF, seeded-PIN migration)

```bat
out\build\x64-debug\stage8_admin_test.exe
```

### Stage 11 test (CSV reader + file-level transaction)

```bat
out\build\x64-debug\stage9_bulk_import_test.exe
```

### Stage 12 test (profit, stock valuation, CSV export)

```bat
out\build\x64-debug\stage10_reports_test.exe
```

Or run the whole suite through CTest — **33 tests**, all green expected:

```bat
ctest --test-dir out\build\x64-debug --output-on-failure
```

Runs from the repository root (it writes `tests/pos_smoke.db`,
`tests/stage1_*_test.db` … per-test scratch DBs, all gitignored). Each test
starts from its own freshly migrated database built from `schema.sql`, so a
previous run never leaks state into the next one and a fresh clone needs no
seeded scratch DB. The suite includes the 41-check `stage32_acceptance_run`
(18-step scripted trading day against a 50-product catalog baked into the
test) and `stage35_pdf_receipt` (PDF vs ESC/POS field-by-field). The individual
binaries above remain runnable on their own. Verifies:
schema idempotency, SHA-256 PIN auth against the seeded digest, `record_sale`
money math (750/50/91/791/1209), stock decrement + void restore, outbox
traceability, text + ESC/POS receipts, stock adjustments (including the
negative-stock guard), the dashboard queries, that the dashboard SQL is
index-backed, and that the read-only analytics statements still parse.

The Stage 1 suite additionally verifies the migration framework: fresh install
reaches the target schema version, a second run is a no-op, a database created
with the pre-Stage-1 schema keeps its products/users/sales while gaining the
electrical-shop structure, no legacy column is dropped, fractional quantities
are rejected, and a migration interrupted at an intermediate version resumes
correctly.

The Stage 4 suite verifies the money and administration repositories:
payments (cashier collections, manager-only supplier payments, supplier and
due-reminder balance reduction, PAID transition, overpayment and direction
mismatches rejected), expenses (date range, category totals, validation), due
reminders (create/update, overdue sweep, paid reminders are closed), user
management (create/rename/role change, last-active-Manager protection, login
stamping, PIN rules shared with the UI) and app settings (typed reads, default
migration values, manager-only writes, no-op writes). Every scenario also
asserts manager/Cashier authorization, audit↔outbox linkage, and rollback
with zero partial rows when the audit or outbox write fails.

The Stage 5 suite verifies sale/void integration: `record_sale` writes the
collected money as an `INBOUND_CUSTOMER`/`SALE` `payments` row (amount = grand
total, method = tender) atomically with the sale, items, stock decrement,
movements, audit and outbox — and validates the acting cashier; `void_sale`
restores stock and reverses that payment, recording the refund in the audit and
outbox; and a failure anywhere leaves zero partial rows across sales, items,
payments, stock, audit and outbox.

The Stage 3 suite verifies the electrical catalog: category/supplier/product
create, update, activate/deactivate and lookups; manager-only authorization for
every write; validation (unit type, prices, tax, reorder level, duplicates,
unknown or inactive references); `PRODUCT_*` / `CATEGORY_*` / `SUPPLIER_*`
audit rows linked to their outbox rows; category renames keeping
`products.category` in sync; `balance_due_cents` never written by the supplier
repository; and rollback leaving zero partial rows when the audit or outbox
write fails.

### Stage status

| Stage | Scope | State |
|---|---|---|
| 1–5 | schema/migrations, transaction + audit/outbox, catalog, finance/admin, sale/void ledger | done |
| 6 | design-system tokens + page layout overhaul | done |
| 7 | grouped left rail, `PageId`, page dispatcher | done |
| 8 | Categories + Suppliers pages, active toggles | done |
| 9 | Payments, Expenses, Due Reminders pages | done |
| 10 | Users, Settings, Activity Log, My Account, About; PBKDF2 PINs; migration v8 | done |
| 11 | CSV bulk import with savepoint-nested atomic commit | done |
| 12 | Reports: profit, valuation, CSV export | done |
| 13 | ESC/POS spooler delivery, About integrity check, import size cap | core done; hardware print **TODO** |
| 14–16 | Customer credit, location dimension, transfers | done |
| 17–19 | Purchase orders, supplier bills, supplier payments, settings, labels, expense reversal | done |
| 20 | Business-day boundary (shop timezone), acceptance run (41 checks), PDF receipt | done |
| 21–25 | Light theme, rail/header, fonts, dashboard, page-fit and DPI scale (5 sizes × 2 scales) | done |

### TODO — printing on hardware

`src/hardware/ReceiptPrinter.cpp` sends the ESC/POS stream to
`settings.printer_path` through the Windows spooler as RAW data. It has been
verified to fail cleanly (unset path, unknown queue) but **no ESC/POS printer
was attached to the development machine**, so a real test print has not been
performed. Set `printer_path` in Settings and press "Print receipt" on the
target model before calling printing done.

### Python verification suite (also exercises the read-only analytics)

```bat
python tests\verify_schema_and_tools.py
```

If `python` is not on `PATH`, use the launcher:

```bat
py -3 tests\verify_schema_and_tools.py
```

The script verifies:

- schema applies cleanly **twice** (idempotent seeds: 3 products, 3 balances, 1 admin)
- WAL mode + foreign keys
- `record_sale` money math: subtotal 750, discount 50, tax 91, grand 791, change 1209
- stock decrement (`98/99`) and void restore (`100/100`)
- outbox stock-movement rows are keyed by real movement ids
- read-only analytics return the expected JSON (voided sales excluded)

---

## Analytics (Hermes tools)

```bat
set "POS_DB_PATH=%LOCALAPPDATA%\POSApp\pos_data.db"
python -c "import sys; sys.path.insert(0,'hermes_tools'); import pos_hermes_tools as t; print(t.get_daily_sales_summary())"
```

`hermes_tools/pos_hermes_tools.py` opens SQLite with `?mode=ro`, so reporting
can never take a write lock on the transactional database.

---

## Schema & migrations

`schema.sql` is the **base schema (migration version 0)** and is applied on
every startup (it is idempotent). Everything introduced after that baseline
is applied by the versioned migrator in `src/db/Migration.cpp`:

| Version | Step | Content |
|---|---|---|
| 1 | `core_shop_tables` | `categories`, `suppliers`, `payments`, `expenses`, `due_reminders`, `audit_logs`, `app_settings` + indexes |
| 2 | `electrical_product_columns` | `products`: `category_id`, `supplier_id`, `unit_type` (`PCS/METER/ROLL/PACK/SET`), `nominal_voltage`, `current_or_wattage`, `brand` |
| 3 | `user_lifecycle_and_outbox_columns` | `users`: `is_active`, `created_at`, `last_login_at`; `sync_queue`: `entity_key`, `audit_id` |
| 4 | `legacy_backfill` | Legacy `products.category` text → `categories` rows, products linked, legacy users get `created_at` |
| 5 | `whole_unit_quantities` | Triggers rejecting fractional `inventory_balances.quantity_on_hand`, `sale_items.quantity`, `stock_movements.delta` |
| 6 | `default_shop_settings` | Shop details, default tax, currency label, receipt header/footer and paths |
| 7 | `electrical_category_defaults` | Seeds Lighting, Wiring, Switches & Sockets, Protection, Tools, Accessories (insert-only, existing categories untouched) |

Rules the migrator guarantees:

- Each step runs in its own `BEGIN IMMEDIATE` transaction; a crash leaves the
  database on the last completed step.
- The version is stored in `PRAGMA user_version` (authoritative) and mirrored
  into `app_settings.schema_version`.
- Columns are added only when missing, so a partially migrated database resumes
  instead of failing.
- Migrations are **additive only**: no legacy table is rebuilt and no legacy
  column is dropped. Existing `cost_price_cents` / `selling_price_cents` remain
  the canonical price columns (the `_cents` convention of this ledger).
- Quantities are whole units (`PCS`, `METER`, `ROLL`, `PACK`, `SET`).
- **`PRAGMA foreign_keys` must be set outside an active transaction.** SQLite
  silently ignores it inside `BEGIN`/`COMMIT`, so a toggle made there appears to
  succeed while FK checks stay unchanged. `DatabaseManager` applies it in
  `applyPragmas()` (autocommit, before any `Transaction`); any code that needs to
  change it during tests must do so before calling `BEGIN`.

## Transactions, audit log and outbox

All writes go through a single atomic unit of work:

| Piece | File | Contract |
|---|---|---|
| `Transaction` | `src/db/Transaction.h/.cpp` | RAII: `BEGIN IMMEDIATE` on construction, `commit()` on success, automatic `ROLLBACK` on scope exit or exception. Exposes `Status` (`Active/Committed/RolledBack`), `rollback_failed()`/`rollback_error()`, and reports a clear `Transaction::commit failed: …` error if SQLite refuses the COMMIT. |
| `write_audit_log()` | `src/db/AuditLog.h/.cpp` | Inserts `audit_logs` (user, action, entity, JSON details). Throws `std::logic_error` outside a transaction; rejects empty types and non-object JSON. |
| `enqueue_outbox()` | `src/db/Outbox.h/.cpp` | Inserts `sync_queue` with `entity_key`, `audit_id`, `payload_json`; normalises the operation to `CREATE/UPDATE/DELETE`. |
| `write_audit_and_enqueue()` | `src/db/Outbox.h/.cpp` | Writes the audit row and its outbox row in one call, linking `sync_queue.audit_id` to `audit_logs.id`, inside the caller's transaction. |

Ledger change, audit row and outbox row therefore always commit or roll back
together. `record_sale`, `void_sale` and `adjust_stock` use the shared helpers.

## Project layout

```
src/core/        money formatting, Product, SHA-256, runtime path resolution
src/db/          DatabaseManager, Migration, Transaction (RAII), AuditLog,
                 Outbox, Authz, CategoryRepository, SupplierRepository,
                 ProductRepository, PaymentRepository, ExpenseRepository,
                 DueReminderRepository, UserRepository, SettingsRepository,
                 SalesRepository, ReportsRepository
src/hardware/    BarcodeScanner (keyboard wedge), ReceiptFormatter (text +
                  ESC/POS), ReceiptPdf (A5 PDF), ReceiptDelivery (fallback
                  chain), BarcodeLabel, ReceiptPrinter (spooler, untested)
src/ui/          main.cpp (paths + schema migration + window/GL lifecycle),
                 App.cpp/App.h (session state, actions, tab shell),
                 ui_common.h (shared ImGui helpers),
                 pages/ one renderer per page (login, checkout, inventory,
                 dashboard, sales/void) and the product/category/supplier
                 editor modals (catalog_forms.cpp)
tests/           33 native test programs (pos_smoke + stage1…stage35,
                 CTest-registered; the 41-check acceptance run is
                 verify_schema_and_tools.py (python)
hermes_tools/    read-only analytics + JSON tool schema
schema.sql       base schema (v0) + idempotent seeds
```

---

## Money & transaction rules

- All amounts are `int64` cents; tax uses basis points (`1500` = 15%).
- `SalesRepository::record_sale` re-reads price/cost/tax from `products`; any
  client-supplied price is ignored.
- Cart discounts are allocated proportionally per line; the last line absorbs
  the integer remainder so line totals sum exactly to the grand total.
- `Transaction` issues `BEGIN IMMEDIATE` and auto-`ROLLBACK`s on any exception.
- Stock never goes negative; every mutation writes a `stock_movements` row and
  an outbox row (`sync_queue`) keyed by that movement id.
- Every sale, void and stock adjustment also writes an `audit_logs` row, and
  the primary outbox row links to it through `sync_queue.audit_id`.
