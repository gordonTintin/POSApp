#include "SalesRepository.h"

#include "Authz.h"
#include "LocationRepository.h"
#include "Outbox.h"
#include "SettingsRepository.h"
#include "ShopSettings.h"
#include "core/BusinessDay.h"
#include "Stmt.h"
#include "Transaction.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <stdexcept>

using nlohmann::json;

namespace pos::db {

namespace {

std::string iso_now() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string iso_compact() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d%H%M%S", &tm);
    return buf;
}

std::string pad6(std::int64_t v) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%06lld", static_cast<long long>(v));
    return buf;
}

} // namespace

// ---------------------------------------------------------------------------
// record_sale
// ---------------------------------------------------------------------------
SaleOutput SalesRepository::record_sale(const SaleInput& in) {
    if (in.lines.empty()) throw std::invalid_argument("record_sale: empty cart");
    if (in.tender_type != "CASH" && in.tender_type != "CARD" && in.tender_type != "MOBILE_MONEY")
        throw std::invalid_argument("record_sale: bad tender_type");
    // An on-account sale keeps a normal tender_type ('CASH') but records the
    // customer in sales.credit_customer_id; the limit is checked at commit.
    if (in.credit_customer_id < 0)
        throw std::invalid_argument("record_sale: bad credit_customer_id");
    for (const auto& l : in.lines)
        if (l.quantity <= 0) throw std::invalid_argument("record_sale: non-positive quantity");

    // Validate the cashier up front (any active user may complete a sale).
    const Actor cashier = require_user(db_, in.cashier_id, "record_sale");

    Transaction tx(db_);

    // -----------------------------------------------------------------
    // 1) Resolve lines against the products table (server-side price
    //    trust: client-sent unit_price / tax_rate_bps are overwritten).
    // -----------------------------------------------------------------
    struct Resolved {
        SaleLineInput in;
        std::string   sku;
        std::int64_t  unit_price  = 0;
        std::int64_t  unit_cost   = 0;
        std::int64_t  line_gross  = 0;   // unit_price * quantity
        std::int64_t  line_discount = 0;
        std::int64_t  line_total  = 0;   // line_gross - line_discount
    };
    std::vector<Resolved> resolved;
    std::int64_t subtotal = 0;
    {
        Stmt q(db_, "SELECT sku, cost_price_cents, selling_price_cents, tax_rate_bps "
                    "FROM products WHERE id = ?1 AND is_active = 1");
        for (const auto& l : in.lines) {
            q.reset();
            q.bind(1, l.product_id);
            if (!q.step())
                throw std::runtime_error("record_sale: product not found or inactive: id=" +
                                         std::to_string(l.product_id));
            Resolved r;
            r.in          = l;
            r.sku         = q.col_text(0);
            r.unit_cost   = q.col_i64(1);
            r.unit_price  = q.col_i64(2);
            r.in.unit_price   = r.unit_price;   // DB wins over client
            r.in.tax_rate_bps = q.col_i64(3);   // DB wins over client
            r.line_gross  = r.unit_price * r.in.quantity;
            subtotal += r.line_gross;
            resolved.push_back(r);
        }
    }
    if (in.discount_total < 0 || in.discount_total > subtotal)
        throw std::invalid_argument("record_sale: bad discount_total");

    // -----------------------------------------------------------------
    // 2) Allocate the cart-level discount proportionally across lines;
    //    the last line absorbs the integer remainder so that
    //    sum(line_total) == grand_total exactly.
    // -----------------------------------------------------------------
    std::int64_t allocated = 0;
    for (size_t i = 0; i < resolved.size(); ++i) {
        if (i + 1 == resolved.size()) {
            resolved[i].line_discount = in.discount_total - allocated;
        } else {
            resolved[i].line_discount =
                subtotal > 0 ? (in.discount_total * resolved[i].line_gross) / subtotal : 0;
            allocated += resolved[i].line_discount;
        }
        resolved[i].line_total = resolved[i].line_gross - resolved[i].line_discount;
    }

    // -----------------------------------------------------------------
    // 3) Tax (integer basis-point math) + totals + change due
    // -----------------------------------------------------------------
    std::int64_t tax_total = 0;
    for (const auto& r : resolved)
        tax_total += (r.line_total * r.in.tax_rate_bps) / 10000;

    std::int64_t discount_total = in.discount_total;
    std::int64_t grand_total    = subtotal - discount_total + tax_total;
    std::int64_t change_due     = 0;
    if (in.tender_type == "CASH") {
        if (in.tendered_amount < grand_total)
            throw std::runtime_error("record_sale: insufficient cash tendered");
        change_due = in.tendered_amount - grand_total;
    }

    // -----------------------------------------------------------------
    // 4) receipt_no — safe under BEGIN IMMEDIATE (we hold the write lock)
    // -----------------------------------------------------------------
    std::string receipt_no;
    {
        Stmt s(db_, "SELECT COALESCE(MAX(id),0)+1 FROM sales");
        s.step();
        receipt_no = "RCP-" + iso_compact() + "-" + pad6(s.col_i64(0));
    }
    const std::string iso = iso_now();

    // -----------------------------------------------------------------
    // 5) Insert sale + sale_items, then check & decrement stock
    // -----------------------------------------------------------------
    SaleOutput out;
    std::vector<std::int64_t> movement_ids;   // real stock_movements.id values
    {
        Stmt ins_sale(db_,
            "INSERT INTO sales (receipt_no, cashier_id, subtotal_cents, discount_total_cents, "
            "tax_total_cents, grand_total_cents, tender_type, tendered_amount_cents, "
            "change_due_cents, status, created_at) "
            "VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,'COMPLETED',?10)");
        ins_sale.bind(1, receipt_no);
        ins_sale.bind(2, in.cashier_id);
        ins_sale.bind(3, subtotal);
        ins_sale.bind(4, discount_total);
        ins_sale.bind(5, tax_total);
        ins_sale.bind(6, grand_total);
        ins_sale.bind(7, in.tender_type);
        ins_sale.bind(8, in.tendered_amount);
        ins_sale.bind(9, change_due);
        ins_sale.bind(10, iso);
        ins_sale.step();

        out.sale_id        = sqlite3_last_insert_rowid(db_.raw());
        out.receipt_no     = receipt_no;
        out.subtotal       = subtotal;
        out.discount_total = discount_total;
        out.tax_total      = tax_total;
        out.grand_total    = grand_total;
        out.change_due     = change_due;

        Stmt ins_item(db_,
            "INSERT INTO sale_items (sale_id, product_id, sku, quantity, unit_price_cents, "
            "unit_cost_cents, tax_rate_bps, discount_cents, line_total_cents) "
            "VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9)");
        for (const auto& r : resolved) {
            ins_item.reset();
            ins_item.bind(1, out.sale_id);
            ins_item.bind(2, r.in.product_id);
            ins_item.bind(3, r.sku);
            ins_item.bind(4, r.in.quantity);
            ins_item.bind(5, r.unit_price);
            ins_item.bind(6, r.unit_cost);
            ins_item.bind(7, r.in.tax_rate_bps);
            ins_item.bind(8, r.line_discount);
            ins_item.bind(9, r.line_total);
            ins_item.step();
        }

        // Stock check + decrement + movement log, all in this transaction, at
        // the caller's location (no default: see SaleInput::location_id).
        const std::int64_t location = in.location_id;
        LocationRepository(db_).require_active(location, "record_sale");
        Stmt chk(db_,
            "SELECT quantity_on_hand FROM inventory_balances "
            "WHERE product_id = ?1 AND location_id = ?2");
        Stmt ins_mv(db_,
            "INSERT INTO stock_movements "
            "    (product_id, location_id, delta, reason, reference, user_id) "
            "VALUES (?1, ?2, ?3, 'SALE', ?4, ?5)");
        Stmt upd_bal(db_,
            "UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand - ?3, "
            "updated_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') "
            "WHERE product_id = ?1 AND location_id = ?2");
        for (const auto& r : resolved) {
            chk.reset();
            chk.bind(1, r.in.product_id);
            chk.bind(2, location);
            if (!chk.step() || chk.col_i64(0) < r.in.quantity)
                throw std::runtime_error("record_sale: insufficient stock for " + r.sku);

            ins_mv.reset();
            ins_mv.bind(1, r.in.product_id);
            ins_mv.bind(2, location);
            ins_mv.bind(3, -r.in.quantity);
            ins_mv.bind(4, receipt_no);
            ins_mv.bind(5, in.cashier_id);
            ins_mv.step();
            movement_ids.push_back(sqlite3_last_insert_rowid(db_.raw()));

            upd_bal.reset();
            upd_bal.bind(1, r.in.product_id);
            upd_bal.bind(2, location);
            upd_bal.bind(3, r.in.quantity);
            upd_bal.step();
            if (sqlite3_changes(db_.raw()) != 1) {
                throw std::runtime_error("record_sale: failed to decrement stock for " + r.sku);
            }
        }
    }

    // -----------------------------------------------------------------
    // 5b) Payment ledger: the collected money is a payment row keyed to the
    //     sale, written in the SAME transaction so the money trail and the
    //     inventory can never diverge. `grand_total` is the net amount taken
    //     (CASH tender includes any change handed back); method = tender.
    //     This is done directly (not via PaymentRepository) because that repo
    //     opens its own transaction — nesting would break the atomicity here.
    // -----------------------------------------------------------------
    //     A sale with credit_customer_id set is "on account": no cash at the
    //     till. It debits the customer's account (customer_ledger CHARGE) and
    //     writes NO payments row, so day_receipts is unaffected.
    const bool on_account = in.credit_customer_id > 0;
    std::int64_t payment_id = 0;
    std::int64_t ledger_id  = 0;
    if (on_account) {
        // Verify the customer and the credit limit inside this transaction so
        // a concurrent payment cannot be missed between check and write.
        Stmt cq(db_,
            "SELECT COALESCE(c.credit_limit_cents,0), c.is_active, "
            "       (SELECT COALESCE(SUM(l.amount_cents),0) FROM customer_ledger l "
            "         WHERE l.customer_id = c.id) "
            "FROM customers c WHERE c.id = ?1");
        cq.bind(1, in.credit_customer_id);
        if (!cq.step())
            throw std::invalid_argument("record_sale: unknown customer id=" +
                                        std::to_string(in.credit_customer_id));
        if (cq.col_i64(1) == 0)
            throw std::invalid_argument("record_sale: customer is inactive");
        const std::int64_t limit   = cq.col_i64(0);
        const std::int64_t balance = cq.col_i64(2);
        // A limit of 0 is still a limit: the charge is over it, and the message
        // says so plainly ("no credit allowed").
        if (limit <= 0)
            throw std::invalid_argument(
                "record_sale: credit limit exceeded (limit is 0: no credit allowed)");
        if (balance + grand_total > limit)
            throw std::invalid_argument(
                "record_sale: credit limit exceeded (balance " + std::to_string(balance) +
                " + charge " + std::to_string(grand_total) + " > limit " +
                std::to_string(limit) + ")");

        // Book the sale against the customer and record that nothing was tendered.
        Stmt upd(db_, "UPDATE sales SET credit_customer_id = ?2, "
                      "       tendered_amount_cents = ?3, change_due_cents = 0 "
                      "WHERE id = ?1");
        upd.bind(1, out.sale_id);
        upd.bind(2, in.credit_customer_id);
        upd.bind(3, grand_total);
        upd.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("record_sale: could not mark the sale on account");

        Stmt ins_ledger(db_,
            "INSERT INTO customer_ledger (customer_id, sale_id, amount_cents, kind, user_id) "
            "VALUES (?1, ?2, ?3, 'CHARGE', ?4)");
        ins_ledger.bind(1, in.credit_customer_id);
        ins_ledger.bind(2, out.sale_id);
        ins_ledger.bind(3, grand_total);
        ins_ledger.bind(4, cashier.id);
        ins_ledger.step();
        ledger_id = sqlite3_last_insert_rowid(db_.raw());
    } else {
        Stmt ins_pay(db_,
            "INSERT INTO payments (direction, reference_type, reference_id, amount_cents, "
            "                      method, paid_at, recorded_by) "
            "VALUES ('INBOUND_CUSTOMER', 'SALE', ?1, ?2, ?3, ?4, ?5)");
        ins_pay.bind(1, out.sale_id);
        ins_pay.bind(2, grand_total);
        ins_pay.bind(3, in.tender_type);
        ins_pay.bind(4, iso);
        ins_pay.bind(5, cashier.id);
        ins_pay.step();
        payment_id = sqlite3_last_insert_rowid(db_.raw());
    }

    // -----------------------------------------------------------------
    // 6) Outbox + audit: the sale CREATE is the primary outbox record and
    //    carries the audit trail (audit_logs row + sync_queue.audit_id), so
    //    ledger, audit and outbox commit or roll back together.
    // -----------------------------------------------------------------
    {
        json sale_payload = {
            {"sale_id",        out.sale_id},
            {"receipt_no",     receipt_no},
            {"cashier_id",     in.cashier_id},
            {"subtotal",       subtotal},
            {"discount_total", discount_total},
            {"tax_total",      tax_total},
            {"grand_total",    grand_total},
            {"tender_type",    in.tender_type},
            {"tendered_amount",in.tendered_amount},
            {"change_due",     change_due},
            {"created_at",     iso},
            {"lines", json::array()}
        };
        for (const auto& r : resolved) {
            sale_payload["lines"].push_back({
                {"product_id",   r.in.product_id},
                {"sku",          r.sku},
                {"quantity",     r.in.quantity},
                {"unit_price",   r.in.unit_price},
                {"unit_cost",    r.unit_cost},
                {"tax_rate_bps", r.in.tax_rate_bps},
                {"line_total",   r.line_total}
            });
        }

        AuditEntry audit;
        audit.user_id     = cashier.id;
        audit.username    = cashier.username;
        audit.action_type = "SALE_CREATED";
        audit.entity_type = "sale";
        audit.entity_id   = out.sale_id;
        audit.details_json = json{
            {"receipt_no",   receipt_no},
            {"grand_total",  grand_total},
            {"tender_type",  in.tender_type},
            {"payment_id",   payment_id},
            {"line_count",   static_cast<std::int64_t>(resolved.size())}
        }.dump();

        OutboxEntry sale_outbox;
        sale_outbox.entity_type  = "sale";
        sale_outbox.entity_id    = out.sale_id;
        sale_outbox.operation    = "CREATE";
        sale_outbox.payload_json = sale_payload.dump();

        write_audit_and_enqueue(db_, audit, sale_outbox);

        // The payment (or, for an on-account sale, the customer-ledger charge)
        // is traced too, keyed to the sale.
        if (on_account) {
            OutboxEntry entry;
            entry.entity_type = "customer_ledger";
            entry.entity_id   = ledger_id;
            entry.operation   = "CREATE";
            entry.entity_key  = "customer_ledger:" + std::to_string(ledger_id);
            entry.payload_json = json{
                {"ledger_id", ledger_id},
                {"sale_id",   out.sale_id},
                {"customer_id", in.credit_customer_id},
                {"amount_cents", grand_total},
                {"kind", "CHARGE"},
                {"recorded_by", cashier.id}
            }.dump();
            enqueue_outbox(db_, entry);
        } else {
            OutboxEntry pay;
            pay.entity_type  = "payment";
            pay.entity_id    = payment_id;
            pay.operation    = "CREATE";
            pay.entity_key   = "payment:" + std::to_string(payment_id);
            pay.payload_json = json{
                {"payment_id", payment_id},
                {"sale_id",    out.sale_id},
                {"amount_cents", grand_total},
                {"method",     in.tender_type},
                {"paid_at",    iso},
                {"recorded_by", cashier.id}
            }.dump();
            enqueue_outbox(db_, pay);
        }

        // One outbox row per stock movement, keyed by the real movement id so
        // the cloud side can trace/replay each inventory mutation directly.
        for (size_t i = 0; i < resolved.size(); ++i) {
            const auto& r = resolved[i];
            OutboxEntry mv;
            mv.entity_type  = "stock_movement";
            mv.entity_id    = movement_ids[i];
            mv.operation    = "CREATE";
            mv.entity_key   = "stock_movement:" + std::to_string(movement_ids[i]) +
                              ":" + receipt_no;
            mv.payload_json = json{
                {"stock_movement_id", movement_ids[i]},
                {"sale_id",           out.sale_id},
                {"product_id",        r.in.product_id},
                {"delta",             -r.in.quantity},
                {"reason",            "SALE"},
                {"reference",         receipt_no},
                {"user_id",           in.cashier_id}
            }.dump();
            enqueue_outbox(db_, mv);
        }
    }

    tx.commit();
    return out;
}

// ---------------------------------------------------------------------------
// void_sale
// ---------------------------------------------------------------------------
void SalesRepository::void_sale(std::int64_t sale_id,
                                std::int64_t manager_id,
                                const std::string& reason) {
    if (reason.empty()) throw std::invalid_argument("void_sale: empty reason");

    // Authorization lives in the data layer, not only in the UI. The audit row
    // records the verified actor's username, not whatever the caller claimed.
    const Actor manager = require_manager(db_, manager_id, "void_sale");

    Transaction tx(db_);

    // 1) Load sale status + lines
    struct Line {
        std::int64_t product_id;
        std::int64_t quantity;
    };
    std::vector<Line> lines;
    std::vector<std::int64_t> restore_movement_ids;
    std::string receipt_no;
    std::string status;
    {
        Stmt s(db_, "SELECT receipt_no, status FROM sales WHERE id = ?1");
        s.bind(1, sale_id);
        if (!s.step()) throw std::runtime_error("void_sale: sale not found");
        receipt_no = s.col_text(0);
        status     = s.col_text(1);
    }
    if (status != "COMPLETED")
        throw std::runtime_error("void_sale: only COMPLETED sales can be voided");

    {
        Stmt s(db_, "SELECT product_id, quantity FROM sale_items WHERE sale_id = ?1");
        s.bind(1, sale_id);
        while (s.step()) lines.push_back({s.col_i64(0), s.col_i64(1)});
    }

    // 2) Mark sale voided
    {
        Stmt s(db_,
            "UPDATE sales SET status='VOIDED', voided_by_id=?2, "
            "                 voided_at=strftime('%Y-%m-%dT%H:%M:%fZ','now'), "
            "                 void_reason=?3 "
            "WHERE id=?1");
        s.bind(1, sale_id);
        s.bind(2, manager_id);
        s.bind(3, reason);
        s.step();
        if (sqlite3_changes(db_.raw()) != 1)
            throw std::runtime_error("void_sale: update failed");
    }

    // 3) Restore stock + movements + balances
    {
        Stmt ins_mv(db_,
            "INSERT INTO stock_movements "
            "    (product_id, location_id, delta, reason, reference, user_id) "
            "VALUES (?1, ?2, ?3, 'VOID_RESTORE', ?4, ?5)");
        Stmt upd_bal(db_,
            "UPDATE inventory_balances SET quantity_on_hand = quantity_on_hand + ?3, "
            "updated_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') "
            "WHERE product_id = ?1 AND location_id = ?2");
        // A void restores to the location the sale decremented, so the balance
        // always returns exactly where it came from.
        // Only the movement's own location is trusted: no path searches for "where
        // the product is now". A SALE movement with no location (a pre-v16 row)
        // refuses the void with a clear error rather than restore to guessing.
        std::int64_t location = 0;
        {
            Stmt q(db_,
                "SELECT id, location_id FROM stock_movements "
                "WHERE reference = ?1 AND reason = 'SALE' ORDER BY id LIMIT 1");
            q.bind(1, receipt_no);
            if (!q.step())
                throw std::runtime_error("void_sale: no SALE stock movement for " + receipt_no);
            location = q.col_i64(1);
        }
        if (location <= 0)
            throw std::runtime_error(
                "void_sale: the SALE movement for " + receipt_no +
                " has no location; refusing to restore stock to a guessed location");
        for (const auto& l : lines) {
            ins_mv.reset();
            ins_mv.bind(1, l.product_id);
            ins_mv.bind(2, location);
            ins_mv.bind(3, l.quantity);
            ins_mv.bind(4, receipt_no);
            ins_mv.bind(5, manager_id);
            ins_mv.step();
            restore_movement_ids.push_back(sqlite3_last_insert_rowid(db_.raw()));

            upd_bal.reset();
            upd_bal.bind(1, l.product_id);
            upd_bal.bind(2, location);
            upd_bal.bind(3, l.quantity);
            upd_bal.step();
            if (sqlite3_changes(db_.raw()) != 1)
                throw std::runtime_error("void_sale: stock restore failed");
        }
    }

    // 3b) Reverse the sale's payments: every INBOUND payment row keyed to this
    //     sale (the checkout row, plus any split or additional collection
    //     recorded later through PaymentRepository) is no longer owed once the
    //     sale is voided. Collect them first so each deletion is traced, then
    //     remove them all in this transaction — the refund is fully audited.
    struct ReversedPayment {
        std::int64_t id;
        std::int64_t amount_cents;
        std::string  method;
        std::string  paid_at;
        std::int64_t recorded_by;
    };
    std::vector<ReversedPayment> reversed_payments;
    std::int64_t reversed_amount_cents = 0;
    {
        Stmt q(db_,
            "SELECT id, amount_cents, method, paid_at, COALESCE(recorded_by, 0) "
            "FROM payments "
            "WHERE direction='INBOUND_CUSTOMER' AND reference_type='SALE' AND reference_id=?1 "
            "ORDER BY id");
        q.bind(1, sale_id);
        while (q.step()) {
            reversed_payments.push_back({q.col_i64(0), q.col_i64(1), q.col_text(2),
                                         q.col_text(3), q.col_i64(4)});
            reversed_amount_cents += q.col_i64(1);
        }
        if (!reversed_payments.empty()) {
            Stmt del(db_,
                "DELETE FROM payments "
                "WHERE direction='INBOUND_CUSTOMER' AND reference_type='SALE' "
                "  AND reference_id = ?1");
            del.bind(1, sale_id);
            del.step();
        }
    }
    // 3c) An on-account sale took no cash: voiding it removes the customer-ledger
    //     charge so the customer's balance returns to where it was. The ledger is
    //     append-only, so the void is recorded as an equal PAYMENT entry against
    //     the same sale, not a delete.
    std::int64_t credit_charge_id    = 0;
    std::int64_t credit_charge_cents = 0;
    {
        Stmt q(db_,
            "SELECT id, amount_cents FROM customer_ledger "
            "WHERE sale_id = ?1 AND kind = 'CHARGE' ORDER BY id LIMIT 1");
        q.bind(1, sale_id);
        if (q.step()) {
            credit_charge_id    = q.col_i64(0);
            credit_charge_cents = q.col_i64(1);
        }
        if (credit_charge_id > 0) {
            Stmt undo(db_,
                "INSERT INTO customer_ledger (customer_id, sale_id, amount_cents, kind, user_id) "
                "SELECT customer_id, sale_id, -amount_cents, 'PAYMENT', ?2 "
                "FROM customer_ledger WHERE id = ?1");
            undo.bind(1, credit_charge_id);
            undo.bind(2, manager_id);
            undo.step();
        }
    }

    // The last reversed id, kept for the legacy single-payment audit field.
    const std::int64_t reversed_payment_id =
        reversed_payments.empty() ? 0 : reversed_payments.back().id;

    // 4) Outbox + audit: the sale UPDATE carries the audit trail, plus one
    //    outbox DELETE per reversed payment row and one CREATE per
    //    VOID_RESTORE movement.
    {
        AuditEntry audit;
        audit.user_id     = manager.id;
        audit.username    = manager.username;
        audit.action_type = "SALE_VOIDED";
        audit.entity_type = "sale";
        audit.entity_id   = sale_id;
        // Every reversed payment id; empty when the sale never had a payment row.
        json reversed_ids = json::array();
        for (const auto& p : reversed_payments) reversed_ids.push_back(p.id);

        // payment_reversed is the highest id (== the only id for
        // single-payment sales), kept for older readers; payment_reversed_ids
        // lists every reversed row.
        audit.details_json = json{
            {"receipt_no", receipt_no},
            {"reason",     reason},
            {"refunded_cents", reversed_amount_cents},
            {"payment_reversed", reversed_payment_id},
            {"payment_reversed_ids", reversed_ids}
        }.dump();

        OutboxEntry sale_outbox;
        sale_outbox.entity_type  = "sale";
        sale_outbox.entity_id    = sale_id;
        sale_outbox.operation    = "UPDATE";
        sale_outbox.payload_json = json{
            {"sale_id",    sale_id},
            {"receipt_no", receipt_no},
            {"status",     "VOIDED"},
            {"voided_by",  manager.id},
            {"reason",     reason},
            {"refunded_cents", reversed_amount_cents},
            {"payment_reversed", reversed_payment_id},
            {"payment_reversed_ids", reversed_ids},
            {"credit_charge_id", credit_charge_id},
            {"credit_reversed_cents", credit_charge_cents}
        }.dump();

        const AuditOutboxResult void_rows = write_audit_and_enqueue(db_, audit, sale_outbox);

        // One outbox DELETE per removed payment row, sharing the void's audit
        // id, so a sync worker removes exactly the rows this void deleted. The
        // payload repeats the full original row so a replay can verify the
        // deletion against the amount recorded at sale time.
        for (const auto& p : reversed_payments) {
            OutboxEntry pay_del;
            pay_del.entity_type = "payment";
            pay_del.entity_id   = p.id;
            pay_del.operation   = "DELETE";
            pay_del.entity_key  = "payment:" + std::to_string(p.id);
            pay_del.audit_id    = void_rows.audit_id;
            pay_del.payload_json = json{
                {"payment_id",     p.id},
                {"sale_id",        sale_id},
                {"receipt_no",     receipt_no},
                {"direction",      "INBOUND_CUSTOMER"},
                {"reference_type", "SALE"},
                {"total_payment_cents", p.amount_cents},
                {"method",         p.method},
                {"paid_at",        p.paid_at},
                {"recorded_by",    p.recorded_by},
                {"reason",         "SALE_VOIDED"}
            }.dump();
            enqueue_outbox(db_, pay_del);
        }

        for (size_t i = 0; i < lines.size(); ++i) {
            OutboxEntry mv;
            mv.entity_type  = "stock_movement";
            mv.entity_id    = restore_movement_ids[i];
            mv.operation    = "CREATE";
            mv.entity_key   = "stock_movement:" + std::to_string(restore_movement_ids[i]) +
                              ":" + receipt_no;
            mv.payload_json = json{
                {"stock_movement_id", restore_movement_ids[i]},
                {"sale_id",           sale_id},
                {"product_id",        lines[i].product_id},
                {"delta",             lines[i].quantity},
                {"reason",            "VOID_RESTORE"},
                {"reference",         receipt_no},
                {"user_id",           manager_id}
            }.dump();
            enqueue_outbox(db_, mv);
        }
    }

    tx.commit();
}

// ---------------------------------------------------------------------------
// UI read helpers
// ---------------------------------------------------------------------------
std::vector<SaleSummaryRow> SalesRepository::list_sales(const std::string& date_yyyy_mm_dd,
                                                        int limit) {
    if (limit <= 0) limit = 200;
    std::vector<SaleSummaryRow> out;
    // Stage 20: the business-timezone window of the day, through the one boundary.
    SettingsRepository settings(db_);
    const auto w = pos::core::utc_window_for(
        date_yyyy_mm_dd, pos::settings::ShopSettings(settings).business_timezone());
    Stmt q(db_,
        "SELECT id, receipt_no, tender_type, status, created_at, grand_total_cents "
        "FROM sales "
        "WHERE created_at >= ?1 AND created_at < ?2 "
        "ORDER BY id DESC LIMIT ?3");
    q.bind(1, w.start_iso);
    q.bind(2, w.end_iso);
    q.bind(3, limit);
    while (q.step()) {
        out.push_back({q.col_i64(0), q.col_text(1), q.col_text(2),
                       q.col_text(3), q.col_text(4), q.col_i64(5)});
    }
    return out;
}

std::optional<SaleReceipt> SalesRepository::receipt_for_sale(std::int64_t sale_id) {
    SaleReceipt r;
    {
        Stmt q(db_,
            "SELECT s.id, s.receipt_no, s.created_at, s.status, s.tender_type, "
            "       COALESCE(c.username,''), s.subtotal_cents, s.discount_total_cents, "
            "       s.tax_total_cents, s.grand_total_cents, s.tendered_amount_cents, "
            "       s.change_due_cents "
            "FROM sales s LEFT JOIN users c ON c.id = s.cashier_id "
            "WHERE s.id = ?1");
        q.bind(1, sale_id);
        if (!q.step()) return std::nullopt;
        r.sale_id              = q.col_i64(0);
        r.receipt_no           = q.col_text(1);
        r.created_at           = q.col_text(2);
        r.status               = q.col_text(3);
        r.tender_type          = q.col_text(4);
        r.cashier              = q.col_text(5);
        r.subtotal_cents       = q.col_i64(6);
        r.discount_total_cents = q.col_i64(7);
        r.tax_total_cents      = q.col_i64(8);
        r.grand_total_cents    = q.col_i64(9);
        r.tendered_amount_cents = q.col_i64(10);
        r.change_due_cents     = q.col_i64(11);
    }
    r.lines = sale_lines(sale_id);
    return r;
}

std::vector<SaleLineRow> SalesRepository::sale_lines(std::int64_t sale_id) {
    std::vector<SaleLineRow> out;
    Stmt q(db_,
        "SELECT si.sku, COALESCE(p.name, si.sku), si.quantity, "
        "       si.unit_price_cents, si.line_total_cents, si.tax_rate_bps "
        "FROM sale_items si LEFT JOIN products p ON p.id = si.product_id "
        "WHERE si.sale_id = ?1 ORDER BY si.id");
    q.bind(1, sale_id);
    while (q.step()) {
        out.push_back({q.col_text(0), q.col_text(1), q.col_i64(2),
                       q.col_i64(3), q.col_i64(4), q.col_i64(5)});
    }
    return out;
}

} // namespace pos::db
