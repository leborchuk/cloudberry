# RPT+ upstream synchronization: November-December 2026

## Context

The Cloudberry port is on branch `rpt`, currently based on `main` at
`92dcf79bb78`, with the RPT branch tip at `ef5c03e13d9`. Its transfer graph
was adapted from the RPT+ artifact, but execution uses Anser producer/consumer
nodes, one reducer InitPlan for the forward pass, and Cloudberry finished-plan
trees.

Upstream `embryo-labs/dynamic-predicate-transfer` has ten newer commits to port
or consciously account for. The local status column is the result of reading
the current code; Stage 1 turns each "likely present" row into a test-backed
verdict.

| Upstream commit | Change | Local status and approach |
| --- | --- | --- |
| `afecee77fb0e` | Stop probes when a downstream hash join cannot emit rows | Likely present: `ExecEnd` cancels a producer that never ran in its own slice (`anserplanexec.c`, producer end path), and `ExecHashJoin` already skips an outer side when the build is empty. Prove with a test |
| `0f130896c468` | Stop probes against finalized empty builds | Partly present: a completed empty Bloom filter rejects every non-NULL key. Early termination is not implemented and is hazardous (all-NULL builds, see rule 2) |
| `87664fc0032d` | Trace keys through null-safe inner joins | Likely present: keys pass through any `HashJoin`/`MergeJoin`/`NestLoop`; ORCA puts `=` into `hashclauses` for `IS NOT DISTINCT FROM` joins, so edges are already built, and they are sound because consumers pass NULL keys. Prove with a test |
| `bfba94357bf0` | Share the direct column comparison check | Upstream refactor; not applicable as a separate change |
| `e78bf738541a` | Build filters before Cartesian row multiplication | Likely present: vertices are base scans, so builds happen per source row. Prove with a test |
| `e852aae8fcad` | Build filters from deduplicated grouping keys | Needs port only if a measured query benefits; upstream is limited to grouping with no aggregate expressions |
| `71d8859f0a4a` | Preserve CTE filter dependencies | Requirement signal only: upstream removes an empty pre-optimization hook. Cloudberry needs its own CTE support (Stage 3) |
| `bac16f561b20` | Trace keys through inner comparisons and fan out `UNION ALL` probes | Tracing part likely present (any join passes keys regardless of extra join quals). Fan-out has no motivating query (see Q4); defer |
| `130c1d818114` | Let host-pruned scans produce without incoming dependencies | Check whether `Result(one-time false)` or pruned Append arms create phantom producers; port only on a repro |
| `a737787c795d` | Preaggregate eligible outer joins | **Not ported** by decision: completely new `Query`-tree rewrite with architecture risk and no motivating query (see Not ported) |

The upstream implementation now targets DuckDB 2.0. Do not cherry-pick its C++
mechanically. Preserve MIT attribution for any adapted algorithm or code and
keep the existing notices in `NOTICE`, `LICENSE`, and
`licenses/LICENSE-mit-duckdb-rpt.txt` accurate.

## Goals

1. Account for all ten upstream commits as **ported**, **already present with
   proof**, or **not applicable with proof**.
2. Spend implementation effort on measured heavy-query opportunities, first
   Q59, then Q95, rather than on upstream feature parity.
3. Remove the measured filtering overhead (about 670 s across the SF1000 suite)
   before adding new transfers.
4. Preserve exact query results and the distributed wait proof: no new
   timeouts, deadlocks, or producer-count mismatches on coordinator or segments.
5. Keep current safe refusals for outer joins, volatile expressions,
   parameterized rescans, and ambiguous key mappings unless a stage explicitly
   proves a narrower rule.

## Non-goals

- Replacing Anser's transport or adopting DuckDB's pipeline implementation.
- Copying DuckDB logical-operator or post-bind APIs into Cloudberry.
- Recursive CTEs, writable CTEs, ordered `UNION`, `UNION` without `ALL`, and
  grouping sets.
- Outer-join preaggregation (`a737787c795d`), or any other `Query`-tree
  rewrite; see Not ported.
- Changing RPT/Anser exclusivity: `anser.runtime_filter` and RPT injection must
  not be mixed without a new shared dependency proof.

## Primary optimizer

All heavy-query evidence was captured with **GPORCA**. Implement and accept
the CTE work on GPORCA plans first:

- GPORCA places a multi-reference CTE in the main tree as `Sequence` plus a
  Shared Scan producer and Shared Scan consumers. The `in_subplan` refusal in
  `rpteligible.cpp` does not apply to that shape.
- GPORCA already pushes the OR of consumer predicates that are expressed on
  CTE columns into the shared producer (Q4: `d_year = 2001 OR d_year = 2002`
  inside `year_total`). It does not push predicates that reach a consumer only
  through a join (Q59: `d_month_seq` on a joined `date_dim`). The latter is the
  RPT niche.
- The PostgreSQL planner inlines CTEs by default (each reference is a separate
  subquery, so no union is needed); shared CTEs appear only with
  `gp_cte_sharing` or PR #2361's `gp_cte_sharing_auto`, and then as subplans
  where the `in_subplan` refusal does apply. Support that shape as a second
  step, after the GPORCA path is accepted.

All correctness tests still run under both optimizers; plan-shape and
performance acceptance is GPORCA-first.

## Architectural mapping

- DuckDB `PhysicalUseBF` corresponds to the consumer execution in
  `gpcontrib/anser/src/anserplanexec.c` and
  `gpcontrib/anser/src/anserbloomconsume.c`; local reducer hops also use
  `gpcontrib/robust_predicate_transfer/src/rptlocal.c`.
- DuckDB `TableOperatorManager` corresponds primarily to
  `gpcontrib/robust_predicate_transfer/src/rptregion.cpp`, with placement and
  deadlock checks in `rpteligible.cpp`.
- DuckDB `TransferBFLinker` corresponds to channel construction and scan
  relinking in `rptforward.cpp` and `rptbackward.cpp`.
- RPT analyzes a finished `PlannedStmt` after the previous planner hook
  (`rptinit.cpp`). CTE work must use `PlannedStmt`, `Plan`, range-table,
  `Sequence`, Shared Scan and slice structures rather than DuckDB logical nodes.
- The forward pass is **one** reducer InitPlan serving all accepted components
  (`rptforwardplan.cpp`), dispatched before the main plan; every forward channel
  is complete before a main-plan consumer subscribes.

## TPC-DS SF1000 evidence and implementation priority

The captured research artifacts are
`plans/rpt-tpcds-sf1000-2026-12/heavy-queries.md`,
`plans/rpt-tpcds-sf1000-2026-12/data/query_summary.csv`, and
`plans/rpt-tpcds-sf1000-2026-12/data/heavy/`. All are GPORCA `EXPLAIN` plans
and timings; **no EXPLAIN ANALYZE of the heavy queries exists yet**, so every
priority below is a hypothesis until Stage 0 confirms where the time goes.

Using the 2026-11-27 Anser-only timings, the six slowest queries are:

| Query | Anser time | Filters off | Evidence-based expectation |
| --- | ---: | ---: | --- |
| Q23 | 3217 s | 3588 s | **No RPT gain.** `best_ss_customer` aggregates all years of `store_sales` with no selective predicate. Negative control. |
| Q67 | 3056 s | 2798 s | **No transfer gain; +9% overhead.** ROLLUP over 8 columns and a window rank dominate; the 12-month filter already reaches `store_sales`. Overhead target (Stage 2), then negative control. |
| Q95 | 2899 s | 2976 s | **Possible, forward-only.** See the Q95 notes below. |
| Q59 | 1608 s | 1367 s | **Primary target, plus +18% overhead.** The weekly aggregate reads about five years of `store_sales`; the consumers need two. |
| Q4 | 972 s | 1080 s | **No RPT gain.** GPORCA already pushes `d_year = 2001 OR 2002` into the shared producer; the remaining customer-level filter is circular (see below). |
| Q78 | 800 s | 1453 s | **Small, optional.** The anti-join inner side (`store_returns`) could be reduced by surviving sales keys; not covered by any upstream commit. |

Filtering overhead without benefit is a separate, already measured problem:
against the run with no runtime filters (2026-11-23), Q67 is +262 s, Q59
+241 s, Q93 +107 s (+34%), Q47 +49 s (+14%), and Q79 +13 s; about 670 s in
total. It appears in the `gp_runtime_filter`, Anser and RPT runs alike. For Q59
it is the cheapest available win and must be understood before new transfers
are added to the same query.

### Q59 (primary target)

Plan (`data/heavy/q59_s1_rpt_new.txt`): `Sequence` with one Shared Scan
producer (`Finalize HashAggregate` grouped by `d_week_seq, ss_store_sk` over
`store_sales ⋈ date_dim` on `ss_sold_date_sk = d_date_sk`, no date filter) and
two Shared Scan consumers. Consumer `share0_ref3` joins `date_dim d` with
`d_month_seq` 1185-1196; consumer `share0_ref2` joins `date_dim d_1` with
`d_month_seq` 1197-1208; the consumers join each other on
`d_week_seq = d_week_seq - 52` (not a Bloom edge). `store_sales` is not
partitioned.

The legal transfer is: the **union** of the week sets of `d` and `d_1` filters
the producer's `date_dim` on `d_week_seq` (a group key, so filtering commutes
with the aggregate); the reduced `date_dim` then filters `store_sales` on
`d_date_sk -> ss_sold_date_sk`. About two of five years qualify. The
aggregate plans 64 partitions and probably spills, so the gain may exceed the
linear row reduction; Stage 0 must measure it.

Required capabilities, and nothing more:

1. Resolve a key from a Shared Scan consumer's output to the producer subtree.
2. Pass a key through `Agg`/`HashAggregate` only when it is a plain group-key
   column (no grouping sets, no expression keys).
3. Combine filters from different consumers of one shared producer with **OR**
   (correctness rule 9).
4. Switch keys inside one vertex in a forward chain: filtered by `d_week_seq`,
   producing on `d_date_sk`.

The explicit `producer_site` model (a producer above a grouping node) is
**not** on this critical path: all producers and consumers here are base scans.

### Q95 (secondary target, forward-only)

Plan (`data/heavy/q95_s1_rpt_new.txt`):

- The `ws_wh` CTE is a `web_sales ⋈ web_sales` self-join on `ws_order_number`
  with `ws_warehouse_sk <> ws_warehouse_sk`, materialized on the coordinator
  through `Gather Motion 4:1` (estimated 7.4 billion rows) and redistributed
  back.
- GPORCA kept only **one** CTE consumer: the redundant first `IN` was dropped,
  and the second `IN` became a `Hash Left Join` of the outer `web_sales ws1_1`
  (preserved side) against `Finalize HashAggregate (wr_order_number)` over
  `web_returns ⋈ ws_wh`, followed by a `Result` filter `count(*) > 0`.
- The selective predicates (60 days, `TX`, `pri`) are applied to `ws1_1`
  **above** the left join.

Consequences:

- The transfer must be forward: `Sequence` runs the CTE producer before the
  main subtree. The reducer must rescan all of `web_sales` for `ws1_1`
  (180 M rows per segment), apply the date, site and address filters as
  incoming hops, and emit an order-number filter.
- The path from `ws1_1.ws_order_number` to the CTE crosses the nullable side
  of a LEFT join (reducing the nullable side by preserved keys is legal), a
  group-key aggregate, and an inner join with `web_returns`; both self-join
  inputs (`ws1`, `ws2`) are consumers in the same class.
- Coordinator materialization and the filter are **not** independent: smaller
  self-join inputs shrink what is gathered to the coordinator. Still measure
  coordinator time separately to attribute the win.

### Q4 (not a target)

The `year_total` CTE is one Shared Scan over an `Append` of three channel
aggregates with six consumers. GPORCA already pushes the union of the
consumers' year predicates into each `date_dim` scan of the producer. The
remaining selective predicates (`year_total > 0`, channel, per-customer
comparisons) apply to aggregate output, so the only key source for a customer
filter is the producer itself: a customer filter can reduce only the cheap
Shared Scan reads, not the fact-table aggregation. Keep Q4 as a negative
control. This also removes the motivating query for `UNION ALL` fan-out.

### Related PRs: #2361 and #2388

- [PR #2361](https://github.com/apache/cloudberry/pull/2361) (open) adds
  `gp_cte_sharing_auto`, off by default, which shares only references without
  pushable quals. It affects the **PostgreSQL planner only**. Reported SF10
  gains include Q23 45.7 s to 25.3 s and Q59 4.0 s to 3.0 s; unconditional
  `gp_cte_sharing` makes Q4, Q11 and Q31 about 6x slower.
- [PR #2388](https://github.com/apache/cloudberry/pull/2388) dispatches
  independent InitPlans together. Its description notes that GPORCA already
  plans those subqueries as joins. RPT has a single reducer InitPlan, so there
  are no independent RPT reducers to overlap; the only interaction is RPT's
  InitPlan being batched with the query's own InitPlans, which must still
  complete before the main plan.

Neither PR is expected to change the GPORCA plans above. Confirm that cheaply
in Stage 0 with a plan-fingerprint diff instead of a full timing matrix. For
the later PostgreSQL-planner CTE step, Q59 references have no pushable quals
(the predicates are join-derived), so `gp_cte_sharing_auto` would share them
and the union transfer applies; an inlined reference needs no union and must
not receive a redundant filter.

## Cross-cutting correctness rules

1. **Result equivalence.** Every new execution test compares RPT off versus on
   with `EXCEPT ALL` in both directions, including duplicates and NULLs.
2. **No false negatives, including NULL semantics.** Producers skip NULL keys
   and consumers pass NULL-keyed rows (`rptlocal.c`, `anser_bloom_scan_qual`).
   This keeps edges from `IS NOT DISTINCT FROM` joins sound. An empty Bloom
   filter therefore does **not** prove an empty build: a build with only NULL
   keys yields an empty filter and can still match NULL probes under
   `IS NOT DISTINCT FROM`. No "empty filter, stop the consumer" logic may ignore
   this.
3. **No phantom dependencies.** A pruned or empty branch must not add a planned
   producer that cannot publish. A valid completed empty filter is not the same
   state as cancellation, timeout, or missing payload.
4. **No ambiguous branch keys.** Never identify a `UNION ALL` output column
   directly with one arm's physical attribute.
5. **No unsafe motion or rescan assumptions.** Validate slices, Motions,
   replicated tables, parameterized paths, and AO/AOCO on coordinator and
   segments.
6. **No moved side effects.** Reject volatile expressions, unsafe error timing,
   grouping sets, and mappings that cannot be proved exact.
7. **Fail open, but not falsely empty.** Missing/cancelled filters pass rows.
8. **No silent feature fallback.** `rpt_transfer_plan()` and DEBUG tracing
   report each new refusal reason and the selected producer/consumer sites.
9. **Shared producers take the union.** Each consumer occurrence of a shared
   CTE is its own vertex. Filters that reach the shared producer through
   different consumers are combined with OR, never applied one after another
   (which intersects them; for Q59 the two week windows are disjoint, so the
   producer would become empty and the query would silently return no rows).
   Implement the union as **one channel with several producer sites** and an
   expected part count equal to their sum, never as several consumers on the
   producer scan. If any contributing consumer has no filter, the producer gets
   no filter. Equivalence classes must never merge through the shared
   producer, so one consumer's filter cannot reach another consumer.
10. **Outer joins under key passthrough.** Keys currently pass through any
    `HashJoin`/`MergeJoin`/`NestLoop` regardless of join type
    (`rpt_key_passthrough`, `AnserKeyPassthroughNode`). Class-level transfer
    must not let a nullable side reduce the preserved side indirectly, for
    example `X ⟕ Y ON a` then `Z ⋈ X ON X.a = Z.a`: Y must never reduce Z.

## Stage 0 — Measure and pin the baseline

### Work

- Record the upstream range and local branch SHA above in the RPT README (there
  is no `docs/design.md` yet; create it here if design notes are needed).
- Run the measurements that `heavy-queries.md` §3 proposed and that were never
  captured:
  - EXPLAIN ANALYZE of Q59, Q95 and Q78 (`rpt_lab.sh analyze`), to show where
    time goes: scan, Bloom probe, join, aggregate spill, coordinator Shared
    Scan.
  - `batch.sh heavy_overhead "93 47 59" "filters_off anser_only rpt_new"` and
    the same for Q67, on the current build.
- Capture `EXPLAIN` fingerprints of Q23, Q67, Q95, Q59, Q4, Q14, Q11, Q31 and
  Q9 on `main`, `main + #2361` (`gp_cte_sharing_auto` off and on), and
  `main + #2388`, under `optimizer=on` and `optimizer=off`. Time only arms
  whose plans differ from `main`. Do not apply either PR to `rpt`.
- Run the existing `unitcheck`, `surveycheck`, `diagnosticcheck`, Anser tests,
  and RPT regression suite.

### Gate

- Q59's EXPLAIN ANALYZE shows that the `store_sales` scan, join and aggregate
  below the Shared Scan dominate its runtime; otherwise re-prioritize before
  Stage 3.
- Q95's EXPLAIN ANALYZE separates coordinator Shared Scan time from the
  self-join and scan time.
- The overhead source for Q59/Q67/Q93 is identified (filter, probe count, or
  placement).

## Stage 1 — Upstream parity proofs

Upstream commits: `afecee77fb0e`, `0f130896c468`, `87664fc0032d`,
`bfba94357bf0`, `e78bf738541a`, `bac16f561b20` (tracing part), `130c1d818114`.

Most of these are expected to be already present. This stage is test-first:
each row becomes a regression test plus a verdict, and code changes happen only
on a failing repro.

### Tests

- Empty forward producer with a nonempty consumer, and the reverse; empty
  backward producer on a qualifying hash build side; empty local reducer hop;
  empty in-place build.
- Co-located hash join whose outer side is empty on one segment, so the build
  never runs there: consumers must not wait (`ExecEnd` cancel path), and the
  result is exact. Record whether the whole channel then fails open; if so,
  note the lost filtering as a known limitation rather than publishing a
  partial filter.
- Build with only NULL keys, joined with `=` and with `IS NOT DISTINCT FROM`
  (rule 2).
- GPORCA hash join on `IS NOT DISTINCT FROM` (its `hashclauses` contain `=`)
  with NULL-heavy keys, and an ordinary equality across it; PostgreSQL planner
  version (NestLoop, no edge).
- Equality traced across `<`, `>`, `<>` inner joins.
- Rule 10 transitivity case: `X ⟕ Y ON a`, `Z ⋈ X ON X.a = Z.a`.
- Two-table and multi-table Cartesian inputs; instrumentation shows Bloom
  builds equal to source rows, not product rows.
- `Result(one-time false)` input and a statically pruned Append arm: no phantom
  producer and no expected-part mismatch.
- High `anser.timeout_ms` with low `statement_timeout`, so an unintended wait
  fails quickly.

### Acceptance

- Every listed upstream commit has a verdict with a test reference.
- Any fix is limited to a reproduced failure. Early consumer termination is not
  added unless a measured case needs it and it covers rule 2.

## Stage 2 — Filtering overhead

Not an upstream commit; driven by the measured ~670 s loss.

### Work

- From Stage 0, find which filter on Q59, Q67, Q93 and Q47 rejects nothing yet
  costs time. The first Q59 suspect is the in-place filter on the unfiltered
  `date_dim` build side, which rejects nothing.
- Fix it with the smallest change in the existing adaptive probing, placement,
  or selectivity gates; do not add a new mechanism if a gate can be tightened.
- Because the overhead also appears in `gp_runtime_filter` and Anser-only runs,
  decide explicitly whether the fix belongs in RPT, Anser, or core, and keep
  RPT/Anser exclusivity intact.

### Acceptance

- Q59, Q67, Q93 and Q47 are no slower than `filters_off` (within noise) under
  the Anser and RPT configurations, and other queries do not regress.

## Stage 3 — Q59: union transfer into a shared CTE producer (GPORCA)

Upstream commit: `71d8859f0a4a` (requirement only).

### Work

Primary files: `rptregion.cpp`, `rptgraph.cpp`, `rpteligible.cpp`,
`rptforward.cpp`, `rptforwardplan.cpp`.

- **Occurrence-aware vertices.** Resolve a Shared Scan consumer's output
  column to the producer subtree, recording the consumer occurrence. Keep
  consumer occurrences and the producer's base scans as distinct graph
  entities; do not merge classes through the producer (rule 9).
- **Group-key passthrough.** Let `rpt_key_passthrough` cross `Agg` when the
  key is a plain group-key `Var`, with no grouping sets, no expression or
  volatile keys. Aggregate outputs are never keys.
- **Union channel.** For a shared producer scan, create one forward channel
  whose producer sites are the reducer scans on the consumer side (`d`, `d_1`),
  each publishing into it; the expected part count is the sum over sites. If
  any consumer path cannot contribute a filter, inject nothing into the
  producer.
- **Key switch inside a vertex.** In the reducer InitPlan, apply the
  union filter to the producer's `date_dim` on `d_week_seq` and emit a filter
  on `d_date_sk` for `store_sales`, within the forward depth limit.
- **Costing.** Include the extra reducer scans and the union channel in the
  component cost model; keep the existing selectivity and key-survival gates.
- Recursive, writable, volatile, and parameterized CTEs remain explicit
  refusals; the `in_subplan` refusal stays unchanged in this stage.
- Keep `rpt_transfer_plan()` output occurrence-aware so the producer, each
  consumer occurrence, and the union channel are visible.

### Tests

- Q59-shaped weekly aggregate with two consumers and **disjoint** key windows:
  exact results (this catches intersection instead of union), the union filter
  reaches the producer `date_dim` and `store_sales`, and retained sales rows
  are instrumented.
- Same shape with one consumer unfiltered: no filter injected into the
  producer.
- Consumers with different join keys into one CTE; CTE joined to another CTE;
  a single-reference CTE.
- Grouping refusal: ROLLUP/CUBE/grouping sets, expression group keys, and an
  aggregate output used as a join key.
- No filter from one consumer appears on another consumer's rows.
- Recursive, writable, volatile and parameterized CTE refusals.
- Exact results under both optimizers; plan-shape assertions under GPORCA.

### Acceptance

- Q59 at SF1000: the week filter reaches `store_sales`, results are exact, no
  waits, and the runtime improves against the post-Stage-2 baseline.
- Q23, Q67 and Q4 plans and runtimes do not regress.

## Stage 4 — Q95: forward transfer across a LEFT join into the CTE

Starts only if Stage 0 shows that the self-join inputs, not just the
coordinator gather, carry enough of Q95's time.

### Work

- Build a forward component rooted at the outer `web_sales ws1_1` reducer with
  incoming date, web site and customer address hops, emitting a
  `ws_order_number` filter.
- Allow the edge to cross the nullable side of the `Hash Left Join` (reducing
  the nullable side by preserved keys is legal), the group-key aggregate on
  `wr_order_number` (Stage 3 passthrough), and the inner join with
  `web_returns`, reaching both self-join inputs `ws1` and `ws2`.
- Forward only: `Sequence` runs the producer first, so no backward or live
  producer is allowed for this shape.
- Cost the extra full `web_sales` reducer scan; refuse when estimated
  selectivity does not repay it.

### Tests

- Q95-shaped CTE self-join with a selective outer semi-join, rewritten by
  GPORCA as a left join plus `count(*) > 0`: exact results, both self-join
  inputs consume the filter, no waits.
- The preserved side of the left join is never reduced by nullable-side keys.
- A nonselective outer predicate: the component is refused by cost.

### Acceptance

- Q95 at SF1000: exact results, reduced self-join input and coordinator gather
  rows, and a measured total-time change attributed between gather and scan.

## Stage 5 — PostgreSQL-planner CTE shapes (optional)

Only after Stage 3 is accepted.

- Under default PostgreSQL planning, CTEs are inlined; Stage 3's group-key
  passthrough already applies per reference, with no union.
- With `gp_cte_sharing` or PR #2361's `gp_cte_sharing_auto`, shared CTEs are
  subplans. Extend the Stage 3 union channel to that shape only with an
  equivalent wait proof replacing the `in_subplan` refusal for forward
  channels; otherwise keep the refusal and document it.
- Do not add a filter to an inlined reference that already received its
  pushed-down quals.

## Deferred work

These need their own proposal and a motivating measurement:

- **Distinct-style grouping deduplication** (`e852aae8fcad`): a separate
  `producer_site` above a grouping node, building one key per group. It only
  applies to grouping with no aggregate expressions and is a possible
  secondary Bloom-build optimization for Q95's `wr_order_number` aggregate.
- **`UNION ALL` fan-out** (`bac16f561b20`, fan-out part): no measured query
  benefits (Q4 is circular, see above). Revisit if a query with a selective
  key into Append arms appears.
- **Q78 anti-join reduction:** reduce `store_returns` (inner side of the
  anti-join) by surviving `store_sales` keys. Legal and not covered by upstream,
  but the expected gain is small (72 M versus 720 M rows per segment).

## Not ported: outer-join preaggregation

Upstream `a737787c795d` is **not ported**, now or as a follow-up of this plan.
Its verdict is **not applicable (rejected by decision)**.

Reasons:

- It is entirely new work, not a sync: a `Query`-tree rewrite before
  `prev_planner_hook`, separate from finished-plan filter injection, with no
  existing Cloudberry code to adapt.
- It brings its own architecture risk: aggregate equivalence across a LEFT
  join (`COUNT` matched/unmatched, widened `SUM`, `AVG` weighting, absent-group
  NULLs), error timing of moved expressions, and interaction with both
  optimizers, distribution policy and the RPT wait proof. Bugs there change
  query results, not just performance.
- No measured heavy query needs it. Q78, the only outer-join-bound query, has a
  cheaper legal lever (the anti-join reduction above).

Do not add an `rpt.outer_preaggregation` GUC, a `rptpreaggregate.cpp` file, or
any other `Query`-tree rewrite in this work. Reopening it requires a separate
design proposal with a motivating measurement.

## Stage 6 — Documentation and final validation

### Documentation

- Update `gpcontrib/robust_predicate_transfer/README.md` with the new
  supported plan shapes, the union rule for shared producers, safe refusals,
  and the per-commit upstream verdict table.

### Performance

Use the existing RPT lab scripts with the pre-port branch as a baseline:

1. Focused microbenchmarks for each new plan shape, including planning time,
   reducer time, Bloom build rows, exchanged bytes and total execution time.
2. TPC-DS SF100 first, then SF1000 when stable, GPORCA first.
3. At least five interleaved runs for focused comparisons; report medians and
   variance, per-query regressions before geomean improvements.
4. Investigate regressions greater than 5% or 50 ms, including queries where
   the new pass declines to inject.
5. Report Q59 and Q95 against their post-Stage-2 baselines, and Q23, Q67 and Q4
   as negative controls.

### Required validation

- `git diff --check`.
- `make -C gpcontrib/robust_predicate_transfer unitcheck surveycheck diagnosticcheck`.
- Anser unit/regression tests affected by shared executor or planner helpers.
- `make -C gpcontrib/robust_predicate_transfer installcheck-with-install` on a
  demo cluster, covering both optimizers.
- `make -C src/test installcheck-cbdb-parallel` for shared planner/executor
  changes.
- Repeated low-`statement_timeout`/high-`anser.timeout_ms` runs to expose wait
  bugs, plus exact-result checks for every new execution shape.

## Suggested commit sequence

1. Stage 0 measurements and fingerprints (artifacts only, no code).
2. Upstream parity tests and verdicts; fixes only for reproduced failures.
3. Filtering-overhead fix.
4. Group-key passthrough through `Agg` and Shared Scan key resolution, with
   refusal tests.
5. Shared-producer union channel and the Q59 forward chain.
6. Q95 forward transfer across the LEFT join, if Stage 0 justifies it.
7. README update and benchmark report.

## Definition of done

- Every one of the ten upstream commits is marked **ported**, **already
  present with proof**, **not applicable with proof**, or **deferred** with a
  reason; none is silently skipped.
- `a737787c795d` is recorded as not ported by decision, and no `Query`-tree
  rewrite was added.
- The filtering overhead on Q59, Q67, Q93 and Q47 is removed or explained.
- Q59 shows the union week filter reaching `store_sales` with exact results and
  a measured speedup; Q95 is either accepted with an attributed gain or
  rejected with measurements.
- No shared producer is ever filtered by the intersection of its consumers'
  filters; a test with disjoint consumer keys proves it.
- All accepted plan shapes return exact results under both optimizers and
  distributed execution, with no new timeout, deadlock or channel-count bug.
- Every refusal is safe, explicit in diagnostics, and covered by a regression
  test.
