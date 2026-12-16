#pragma once

#include "DatabaseManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pos::db {

struct SaleLineRow;

struct SaleLineInput {
    std::int64_t product_id = 0;
    std::int64_t quantity   = 0;
    // unit_price / tax_rate_bps are accepted from the client but ALWAYS
    // overwritten from the products table inside the transaction.
    std::int64_t unit_price   = 0;
    std::int64_t tax_rate_bps = 0;
};

struct SaleInput {
    std::int64_t cashier_id = 0;
    std::string  tender_type;                 // CASH | CARD | MOBILE_MONEY
    std::int64_t tendered_amount = 0;         // minor units, CASH only
    std::int64_t discount_total  = 0;         // minor units, cart-level
    std::vector<SaleLineInput> lines;
    // Where the stock comes from / is restored to. Required: no default, so no
    // call site can silently rely on an implicit Main.
    std::int64_t location_id = 0;
    // > 0 charges the sale to that customer's account ("on account"): the
    // stored tender_type stays a normal value ('CASH'), no payments row is
    // written, tendered_amount is set to grand_total and change_due to 0, and
    // the credit is recorded as a customer_ledger CHARGE. 0 = normal sale.
    std::int64_t credit_customer_id = 0;
};

struct SaleOutput {
    std::int64_t sale_id = 0;
    std::string  receipt_no;
    std::int64_t subtotal       = 0;
    std::int64_t discount_total = 0;
    std::int64_t tax_total      = 0;
    std::int64_t grand_total    = 0;
    std::int64_t change_due     = 0;
};

// Lightweight row used by the UI sales/void list.
struct SaleSummaryRow {
    std::int64_t sale_id = 0;
    std::string  receipt_no;
    std::string  tender_type;
    std::string  status;
    std::string  created_at;
    std::int64_t grand_total = 0;
};

// A printable sale: header fields plus lines, read straight from the ledger so
// a reprint never depends on the in-session checkout state.
struct SaleReceipt {
    std::int64_t sale_id = 0;
    std::string  receipt_no;
    std::string  created_at;
    std::string  status;
    std::string  tender_type;
    std::string  cashier;
    std::int64_t subtotal_cents       = 0;
    std::int64_t discount_total_cents = 0;
    std::int64_t tax_total_cents      = 0;
    std::int64_t grand_total_cents    = 0;
    std::int64_t tendered_amount_cents = 0;
    std::int64_t change_due_cents     = 0;
    std::vector<SaleLineRow> lines;
};

// One line of a persisted sale, joined with the product name for reprints.
struct SaleLineRow {
    std::string  sku;
    std::string  name;
    std::int64_t quantity         = 0;
    std::int64_t unit_price_cents = 0;
    std::int64_t line_total_cents = 0;
    // Stage 20 Phase 3a: the rate stored on the line, so a reprint's PDF can show
    // the tax breakdown exactly as the sale recorded it.
    std::int64_t tax_rate_bps     = 0;
};

class SalesRepository {
public:
    explicit SalesRepository(DatabaseManager& db) : db_(db) {}

    // Atomic checkout: BEGIN IMMEDIATE, insert sale + items, decrement stock,
    // append stock_movements + sync_queue outbox rows, COMMIT. Any failure rolls back.
    SaleOutput record_sale(const SaleInput& in);

    // Manager-only void: marks sale VOIDED, restores stock via VOID_RESTORE
    // movements, enqueues an outbox UPDATE. Original sale row stays immutable
    // except for status/voided_* audit fields.
    //
    // Every INBOUND_CUSTOMER / SALE payment row linked to the sale is deleted
    // in the same transaction and traced by an outbox DELETE row (one per
    // payment, sharing the SALE_VOIDED audit id) so a sync worker removes them.
    void void_sale(std::int64_t sale_id,
                   std::int64_t manager_id,
                   const std::string& reason);

    // UI queries (read-only).
    std::vector<SaleSummaryRow> list_sales(const std::string& date_yyyy_mm_dd,
                                           int limit = 200);
    std::vector<SaleLineRow> sale_lines(std::int64_t sale_id);

    // Full sale header + lines for a reprint (voided sales included, so a
    // reprint can mark itself VOIDED). Returns std::nullopt for an unknown id.
    std::optional<SaleReceipt> receipt_for_sale(std::int64_t sale_id);

private:
    DatabaseManager& db_;
};

} // namespace pos::db
