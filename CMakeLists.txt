cmake_minimum_required(VERSION 3.21)
project(POSApp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# vcpkg toolchain (set VCPKG_ROOT or pass -DCMAKE_TOOLCHAIN_FILE)
if(DEFINED ENV{VCPKG_ROOT})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "vcpkg toolchain" FORCE)
endif()

find_package(SQLite3 REQUIRED)
find_package(SDL2 CONFIG REQUIRED)
find_package(OpenGL REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# Dear ImGui via FetchContent (SDL2 + OpenGL3 backends).
# Pinned to the commit behind tag v1.91.6 so a moved tag cannot change the
# build (reproducible + supply-chain safe).
include(FetchContent)
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        993fa347495860ed44b83574254ef2a317d0c14f  # v1.91.6
)
FetchContent_MakeAvailable(imgui)

add_library(pos_core STATIC
    src/core/CsvParser.cpp
    src/core/Currency.cpp
    src/core/ElectricalProduct.cpp
    src/core/BusinessDay.cpp
    src/core/Paths.cpp
    src/core/PinHash.cpp
    src/core/Sha256.cpp
    src/db/DatabaseManager.cpp
    src/db/AuditLog.cpp
    src/db/AuditLogRepository.cpp
    src/db/Authz.cpp
    src/db/CategoryRepository.cpp
    src/db/CustomerRepository.cpp
    src/db/LocationRepository.cpp
    src/db/TransferRepository.cpp
    src/db/PurchaseOrderRepository.cpp
    src/db/SupplierBillRepository.cpp
    src/db/ShopSettings.cpp
    src/db/DueReminderRepository.cpp
    src/db/ExpenseRepository.cpp
    src/db/FileTransaction.cpp
    src/db/Migration.cpp
    src/db/Outbox.cpp
    src/db/PaymentRepository.cpp
    src/db/ProductRepository.cpp
    src/db/ReversalRepository.cpp
    src/db/ReportsRepository.cpp
    src/db/SalesRepository.cpp
    src/db/SettingsRepository.cpp
    src/db/SupplierRepository.cpp
    src/db/Transaction.cpp
    src/db/UserRepository.cpp
    src/hardware/ReceiptFormatter.cpp
    src/hardware/ReceiptPdf.cpp
    src/hardware/ReceiptDelivery.cpp
    src/hardware/BarcodeLabel.cpp
    src/hardware/ReceiptPrinter.cpp
)
target_include_directories(pos_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(pos_core PUBLIC SQLite3::SQLite3 nlohmann_json::nlohmann_json)
if(WIN32)
    # ReceiptPrinter opens the spooler API (OpenPrinter/StartDocPrinter/...).
    target_link_libraries(pos_core PUBLIC winspool)
endif()

# App + pages + ImGui core, shared by pos_app and stage25_confirmations_test so
# the test exercises the same code the app runs. The SDL2/GL backends are linked
# only into pos_app, which owns the window.
add_library(pos_ui STATIC
    src/ui/App.cpp
    src/ui/pages/login_page.cpp
    src/ui/pages/checkout_page.cpp
    src/ui/pages/inventory_page.cpp
    src/ui/pages/catalog_forms.cpp
    src/ui/pages/dashboard_page.cpp
    src/ui/pages/sales_page.cpp
    src/ui/pages/categories_page.cpp
    src/ui/pages/suppliers_page.cpp
    src/ui/pages/payments_page.cpp
    src/ui/pages/expenses_page.cpp
    src/ui/pages/due_reminders_page.cpp
    src/ui/pages/customers_page.cpp
    src/ui/pages/transfers_page.cpp
    src/ui/pages/purchase_orders_page.cpp
    src/ui/pages/supplier_bills_page.cpp
    src/ui/pages/money_forms.cpp
    src/ui/pages/users_page.cpp
    src/ui/pages/settings_page.cpp
    src/ui/pages/activity_log_page.cpp
    src/ui/pages/account_pages.cpp
    src/ui/pages/bulk_import_page.cpp
    src/ui/pages/reports_page.cpp

    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
)
target_link_libraries(pos_ui PUBLIC pos_core SDL2::SDL2)
target_include_directories(pos_ui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(pos_ui PUBLIC POS_APP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(pos_app
    src/ui/main.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_link_libraries(pos_app PRIVATE pos_ui SDL2::SDL2main SDL2::SDL2 OpenGL::GL)

# The app resolves schema.sql at runtime: ship a copy next to the executable.
add_custom_command(TARGET pos_app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/schema.sql"
            "$<TARGET_FILE_DIR:pos_app>/schema.sql"
    COMMENT "Copying schema.sql next to pos_app.exe")

# Native smoke test for the transactional layer (no Python required).
add_executable(pos_smoke tests/pos_smoke.cpp)
target_link_libraries(pos_smoke PRIVATE pos_core)

# Stage 3 verification: category, supplier and electrical product repositories.
add_executable(stage3_catalog_test tests/stage3_catalog_test.cpp)
target_link_libraries(stage3_catalog_test PRIVATE pos_core)

# Stage 4 verification: payments, expenses, due reminders, users, settings.
add_executable(stage4_finance_admin_test tests/stage4_finance_admin_test.cpp)
target_link_libraries(stage4_finance_admin_test PRIVATE pos_core)

# Stage 5 verification: sale/void integration with domain records + rollback.
add_executable(stage5_sale_integration_test tests/stage5_sale_integration_test.cpp)
target_link_libraries(stage5_sale_integration_test PRIVATE pos_core)

# Stage 10 verification: audit reader + PIN KDF + seeded-PIN migration.
add_executable(stage8_admin_test tests/stage8_admin_test.cpp)
target_link_libraries(stage8_admin_test PRIVATE pos_core)

# Stage 11 verification: CSV reader + file-level transaction (bulk import).
add_executable(stage9_bulk_import_test tests/stage9_bulk_import_test.cpp)
target_link_libraries(stage9_bulk_import_test PRIVATE pos_core)

# Stage 12 verification: profit, stock valuation and CSV export.
add_executable(stage10_reports_test tests/stage10_reports_test.cpp)
target_link_libraries(stage10_reports_test PRIVATE pos_core)

# Stage 15 verification: shared reversals + net receipts.
add_executable(stage12_reversal_test tests/stage12_reversal_test.cpp)
target_link_libraries(stage12_reversal_test PRIVATE pos_core)

# Stage 17a-1 verification: additive location dimension.
add_executable(stage14_location_test tests/stage14_location_test.cpp)
add_executable(stage15_location_scope_test tests/stage15_location_scope_test.cpp)
add_executable(stage16_rebuild_test tests/stage16_rebuild_test.cpp)
add_executable(stage17_transfer_test tests/stage17_transfer_test.cpp)
add_executable(stage18_main_location_test tests/stage18_main_location_test.cpp)
add_executable(stage19_purchase_order_test tests/stage19_purchase_order_test.cpp)
add_executable(stage20_supplier_bill_test tests/stage20_supplier_bill_test.cpp)
add_executable(stage21_settings_test tests/stage21_settings_test.cpp)
add_executable(stage22_label_test tests/stage22_label_test.cpp)
add_executable(stage23_printer_test_test tests/stage23_printer_test_test.cpp)
target_link_libraries(stage14_location_test PRIVATE pos_core)
target_link_libraries(stage15_location_scope_test PRIVATE pos_core)
target_link_libraries(stage16_rebuild_test PRIVATE pos_core)
target_link_libraries(stage17_transfer_test PRIVATE pos_core)
target_link_libraries(stage18_main_location_test PRIVATE pos_core)
target_link_libraries(stage19_purchase_order_test PRIVATE pos_core)
target_link_libraries(stage20_supplier_bill_test PRIVATE pos_core)
target_link_libraries(stage21_settings_test PRIVATE pos_core)
target_link_libraries(stage22_label_test PRIVATE pos_core)
target_link_libraries(stage23_printer_test_test PRIVATE pos_core)

# Stage 16 verification: customer credit accounts.
add_executable(stage13_credit_test tests/stage13_credit_test.cpp)
target_link_libraries(stage13_credit_test PRIVATE pos_core)

# Stage 14 verification: reprint lookup, product toggle, sample CSV.
add_executable(stage11_safety_test tests/stage11_safety_test.cpp)
target_link_libraries(stage11_safety_test PRIVATE pos_core)

# Nested Transaction / FileTransaction savepoint independence.
add_executable(transaction_nesting_test tests/transaction_nesting_test.cpp)
target_link_libraries(transaction_nesting_test PRIVATE pos_core)

# Stage 1 verification: migration framework + electrical shop schema.
add_executable(stage1_migration_test tests/stage1_migration_test.cpp)
target_link_libraries(stage1_migration_test PRIVATE pos_core)

# Stage 2 verification: transaction guard + shared audit/outbox writers.
add_executable(stage2_audit_outbox_test tests/stage2_audit_outbox_test.cpp)
target_link_libraries(stage2_audit_outbox_test PRIVATE pos_core)

# Register them with CTest so `ctest --test-dir out/build/x64-debug` works.
enable_testing()
add_test(NAME pos_smoke
         COMMAND pos_smoke
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage1_migration
         COMMAND stage1_migration_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage2_audit_outbox
         COMMAND stage2_audit_outbox_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage3_catalog
         COMMAND stage3_catalog_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage4_finance_admin
         COMMAND stage4_finance_admin_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage5_sale_integration
         COMMAND stage5_sale_integration_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage8_admin
         COMMAND stage8_admin_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage9_bulk_import
         COMMAND stage9_bulk_import_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage10_reports
         COMMAND stage10_reports_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage11_safety
         COMMAND stage11_safety_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage12_reversal
         COMMAND stage12_reversal_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME transaction_nesting
         COMMAND transaction_nesting_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage13_credit
         COMMAND stage13_credit_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage14_location
         COMMAND stage14_location_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage15_location_scope
         COMMAND stage15_location_scope_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage16_rebuild
         COMMAND stage16_rebuild_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage17_transfer
         COMMAND stage17_transfer_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage18_main_location
         COMMAND stage18_main_location_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage19_purchase_order
         COMMAND stage19_purchase_order_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage20_supplier_bill
         COMMAND stage20_supplier_bill_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage21_settings
         COMMAND stage21_settings_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage22_label
         COMMAND stage22_label_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME stage23_printer_test
         COMMAND stage23_printer_test_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_executable(stage24_must_change_pin_test tests/stage24_must_change_pin_test.cpp)
target_link_libraries(stage24_must_change_pin_test PRIVATE pos_core)
add_test(NAME stage24_must_change_pin
         COMMAND stage24_must_change_pin_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Stage 19a: Apply adjustment through the per-dialog confirm. Links pos_ui (the
# same App + pages as pos_app) and drives the actions headlessly.
add_executable(stage25_confirmations_test tests/stage25_confirmations_test.cpp)
# dbghelp provides the in-test stack trace (no debugger is installed here).
target_link_libraries(stage25_confirmations_test PRIVATE pos_ui dbghelp)
add_test(NAME stage25_confirmations
         COMMAND stage25_confirmations_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Stage 19b-1: Checkout hotkeys (F1 complete, F2 print) driven through the same
# dispatch point the app uses; also asserts Enter is still scanner-only.
add_executable(stage26_hotkeys_test tests/stage26_hotkeys_test.cpp)
target_link_libraries(stage26_hotkeys_test PRIVATE pos_ui dbghelp)
add_test(NAME stage26_hotkeys
         COMMAND stage26_hotkeys_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_executable(stage27_expense_reversal_test tests/stage27_expense_reversal_test.cpp)
target_link_libraries(stage27_expense_reversal_test PRIVATE pos_core dbghelp)
add_test(NAME stage27_expense_reversal
         COMMAND stage27_expense_reversal_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_executable(stage28_range_reports_test tests/stage28_range_reports_test.cpp)
target_link_libraries(stage28_range_reports_test PRIVATE pos_core dbghelp)
add_test(NAME stage28_range_reports
         COMMAND stage28_range_reports_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_executable(stage29_per_cashier_test tests/stage29_per_cashier_test.cpp)
target_link_libraries(stage29_per_cashier_test PRIVATE pos_core dbghelp)
add_test(NAME stage29_per_cashier
         COMMAND stage29_per_cashier_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_executable(stage30_supplier_payments_test tests/stage30_supplier_payments_test.cpp)
target_link_libraries(stage30_supplier_payments_test PRIVATE pos_core dbghelp)
add_test(NAME stage30_supplier_payments
         COMMAND stage30_supplier_payments_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
# Stage 20: the business-day boundary (fails on the unfixed code; see the report).
add_executable(stage31_business_day_test tests/stage31_business_day_test.cpp)
target_link_libraries(stage31_business_day_test PRIVATE pos_core dbghelp)
add_test(NAME stage31_business_day
         COMMAND stage31_business_day_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_executable(stage32_acceptance_run tests/stage32_acceptance_run.cpp)
target_link_libraries(stage32_acceptance_run PRIVATE pos_core dbghelp)
add_test(NAME stage32_acceptance_run
         COMMAND stage32_acceptance_run
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_executable(stage35_pdf_receipt_test tests/stage35_pdf_receipt_test.cpp)
target_link_libraries(stage35_pdf_receipt_test PRIVATE pos_core dbghelp)
add_test(NAME stage35_pdf_receipt
         COMMAND stage35_pdf_receipt_test tests/acceptance_run.db
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
