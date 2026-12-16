# Stage 27 policy record — decisions, recorded 2026-12-16

Source: Stage 26 build prompt — the answers to the three open questions from
`stage-26-assessment.md` (§2.2 dashboard, §3.4 credit/points policy, 1b money
input). **These are decisions. Do not re-open them.** The constants marked
**[chosen]** are the ones picked when recording (the prompt delegated the
choice); the rest are verbatim decisions.

> **Location:** this file lives in the repo at `plan/stage-27-policy.md`
> alongside `plan/next-decision.md` (moved from the OpenCode plan directory by
> the Stage 26 build, Step 0). The earlier copy at `docs/stage-27-policy.md` in
> the pre-squash working tree was lost in the v1.0.0 orphan-squash push and is
> not in any commit; this record supersedes it and is the authoritative record
> of the credit / points / money-input decisions.

## 1 — Credit sales: manager decides, risk is context for record-keeping only

- A credit sale is **not hard-blocked** by limit or risk. The manager confirms
  it through the **existing confirm-dialog seam** (`ConfirmDialog`).
- The dialog shows: customer, credit limit, balance, available credit, risk
  band (low/high), debt age (oldest unpaid charge, from
  `customer_ledger.created_at`), points balance, and the sale total.
- **Risk band is for record-keeping and context — it does not block.**
  - Low = within limit AND no charge older than N days.
  - High = over limit, OR any charge older than N days, OR a prior manager
    override on record.
  - **N = 30 days [chosen]** — a constant, not a setting (no schema needed;
    can be promoted to a setting later without migration). Do not invent a
    score.
- **Every override is audited** (existing audit log + `sync_queue` outbox): who
  approved, the band, the balance/available at the moment. No reason-free
  credit approval.
- **Cashier cannot approve credit — the manager is required.** If no manager is
  signed in, refuse with a clear message that a manager must approve.
- The customer history (charges, payments, reversals, band at each decision)
  must be visible on the Customers page and in the audit log.
- **Unpaid-charge allocation: FIFO — oldest charge first [chosen].** Needed to
  define "oldest unpaid charge" for debt age and the band; payments settle the
  oldest charges first. (This was question 2 of the assessment's §3.4 list;
  recorded here as part of the answer.)

## 2 — Points: a loyalty guide, shipped but not load-bearing

- **Informational only:** earned per sale, shown on the customer account and in
  the manager's credit-decision dialog as loyalty context. **Not redeemable,
  not spendable, not a discount, not blocking anything** in this arc.
- **Storage: a separate `customer_points` table** — do NOT widen
  `customer_ledger`'s kind CHECK. Append-only earn rows.
- **Accrual:** on the grand total at commit time (credit and cash),
  **1 point per KSh 100 [chosen]** — a constant, not a setting (same rationale
  as N; promote to a setting later only if the shop asks). A void reverses the
  points with the void, **in the same atomic transaction as the stock
  restore**.
- **Redemption is explicitly deferred** — the table and display ship; spending
  does not. Say so in the release note.

## 3 — Money input: KSh major units, normal maths, no raw cents

- **Stored unit stays `int64_t` minor units — unchanged and not negotiable.**
- Input and display move to KSh: the user types normal maths (5, 5.50, 1200);
  the field converts at the UI boundary (5.50 → 550); displays back as
  KSh 5.50.
- **No raw-cent input fields anywhere** — "Discount (cents)", "Tendered
  (cents)", "Credit limit (cents)" become KSh major-unit inputs.
- `format_money_into` and the acceptance-run assertions are **unchanged** (they
  operate on stored minor units).
- **Parse rules (written down, tested):** digits, optional one decimal point,
  up to two decimals; reject non-numeric and negative with a clear message;
  5 = KSh 5.00; 5.5 = KSh 5.50; 5.555 rejected, not silently truncated.
  Rounding only at parse time; the math after is integer minor units.
- `currency_label` = **KSh** in Settings and on every money field and receipt.
  No mention of KRA anywhere. VAT/PIN fields are receipt header/footer
  settings, not a tax change.
- This is **UI-boundary conversion** — if it appears to require a repository
  signature change, **stop and report**; the acceptance run is the safety net
  and not needing it is the proof the boundary was respected.

## 4 — Dashboard revisit: its own sub-stage, not this arc (list collected, not built)

Function list collected from `src/ui/pages/dashboard_page.cpp` (573 lines) on
2026-12-16 — **collect only, do not build**:

| # | Function | Lines | Status |
|---|---|---|---|
| 1 | Toolbar (date, Refresh/Today/Yesterday, loading, error state) | 107–137 | exists |
| 2 | Hero KPI strip — **pinned above** `##dash_grid`: Gross sales (money, delta), Transactions (count, delta), Net receipts (money, no delta), Avg basket (money, delta) | 142–177 | exists; **profit KPI absent** (the `profit_summary` repository read exists but is not on the Dashboard) |
| 3 | 14-day sales analysis bar graph + hover tooltip + window summary strip (window total / sales / net receipts) | 193–320 | exists |
| 4 | Tender mix (window) — progress bars | 328–366 | exists |
| 5 | Best days (window) — top-5 ranked table with per-row bars | 368–442 | exists |
| 6 | Recent sales (today) — Time/Receipt/Tender/Status dot/**Total (money)** | 447–494 | exists; Total is the only money column inside the scroll region |
| 7 | Tender breakdown (today) — Tender/Count/**Total (money)** | 496–515 | exists |
| 8 | Low stock | 517–539 | exists |
| 9 | Top sellers (today) — SKU/Name/Units/**Revenue (money)** | 541–563 | exists |
| 10 | Footer as-of stamp | 565–569 | exists |
| 11 | Category rollup | — | **absent — deferred repository read**: read-only `ReportsRepository` rollup-by-category over a window (named in `ui-plan.md` §Deferred and `plan/next-decision.md` #10). Do not add the repository method in a UI-only pass. |

The "cannot see the sale numbers of money" complaint maps to: hero money KPIs
**are** pinned and visible (Stage 25 probe confirms at all sizes); the money
inside the scroll region is the Recent-sales Total column.

### Revisit decision — REVIEWED AND FINAL (2026-12-17, next prompt builds this)

Scope: a **small UI-only commit** on the same gates as 26.1/26.2.

1. **Pin the day's money numbers above the scroll.** Move the day's Total above
   the recent-sales list as a **one-line pinned strip**: `Today: KSh X · N sales
   · avg KSh Y`. Keep the hero KPI strip pinned exactly as it is. Do **not** pin
   the Recent-sales table rows — the strip is the answer; the table can scroll.
2. **Add the profit KPI to the hero strip.** The `profit_summary` read already
   exists (confirmed in the assessment) — it is the one KPI whose data is
   already there and the one a shop owner asks for. If the strip becomes five
   KPIs, the probe at **1280×720 and 1024×720** decides whether it fits or
   wraps: **if it wraps, use four KPIs and put profit in the pinned day strip.**
3. **Category rollup stays deferred** — named, not built; it is a repository
   read (item 11). Do not add the repository method in this pass.
4. **Everything else stays as is** — the 14-day graph, tender mix, best days,
   top sellers, low stock, and as-of footer are for a later dashboard pass, not
   this prompt.

## Deferred list (unchanged)

The ten from `release-note-v1.0.0-proposed.md` (B3 fractional units, B2
per-location cost, reversal-store unification, C6 multi-location UI, A2
hold/park, Option B seam split, C7 stronger hashing, C8 settings audit detail,
demo-seed removal, category rollup) — plus Stage 27's own redemption deferral
(above).