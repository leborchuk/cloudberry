# Phase 1 follow-up review

The revised patch runs the vectorized region under both planners. The saved measurements reproduce a roughly 16× SF10 `count(*)` speedup. All 12 timing summaries reconcile with the 84 raw samples. The original review found two batch-count blockers and a nested row-security gap; all three are now fixed and covered by the vector regression schedule.

## Findings

1. **Resolved — `EXPLAIN VERBOSE` could spin indefinitely on a batch-count plan.** The count region puts `INDEX_VAR(1)` in its output target list, then copies that expression into `custom_scan_tlist`. The deparser resolves the variable through `custom_scan_tlist` and finds the same variable again. The targeted probe reproduced the spin, with CPU samples in `resolve_special_varno` and `get_tle_by_resno`. Give the scan tuple list a non-self-referential expression representing the synthetic `int8` output and add `EXPLAIN (VERBOSE, COSTS OFF)` coverage under both planners. [Count target lists](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L317) · [Deparser](../../../src/backend/utils/adt/ruleutils.c#L7748)

**Resolution:** `custom_scan_tlist` now contains a copy of the original partial `count(*)` `Aggref`. This avoids the self-reference and lets the combining-aggregate deparser resolve the partial aggregate correctly. Verbose explains complete under both planners and are covered in `sql/vec_exec.sql`.

2. **Resolved — Batch count could skip volatile expressions that stock execution evaluates.** Eligibility checks the child scan's quals, then replaces its target list. On a 10-row PAX table, `SELECT count(*) FROM (SELECT pg_sleep(0.1) FROM t) s` returned `10` in 507 ms with vectorization off and 1.1 ms with it on. The count was equal, but the rewrite removed the sleeps. Refuse batch count when the child target list contains volatile expressions. Add a regression with an observable effect so it can assert behavior without relying on elapsed time. [Count matcher and replacement](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L289)

**Resolution:** the count matcher calls `contain_volatile_functions` on the finalized child target list. A regression compares sequence state after stock and enabled execution of a count over `nextval`. It verifies that stock evaluation occurred and that enabling vectorization did not remove or repeat the side effect. ORCA already removes this volatile target in its stock plan, so the observable regression uses the Postgres planner.

3. **Resolved — Nested row-security queries could bypass the eligibility guard.** The pre-planning check inspects only the outer query's range table. With a policy of `id < 4`, the direct scan stayed stock, but `SELECT id FROM (SELECT id FROM t OFFSET 0) s` produced `Custom Scan (Vectorized Region)`. The policy still returned only `{1,2,3}` in the probe. The gap is in the documented refusal and matters before more filtering moves into the region. Walk nested queries when collecting secured relations, or refuse the entire statement when it has row security. [Security collection](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L341) · [Recursive plan rewrite](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L259)

**Resolution:** the planner hook now refuses the complete statement whenever `parse->hasRowSecurity` is set, including nested queries. Regression coverage checks direct and nested stock scans and exact policy-filtered results under both planners.

## Verification

The previous node-tag bug is fixed. The temporal decoder distinguishes PostgreSQL-epoch PAX values from Unix-epoch lake data. The UTF-8 guard and `bpchar` padding changes are in place, and the exported batch has a query-context cleanup callback. After these follow-up fixes, the final PAX build passes and the saved vector regression log reports 3/3 passing with the new probes included. The wider PAX suite remains at 31/34; its failures are the known environment-sensitive `cbdb_parallel`, `cluster`, and `db_size_functions` cases. Phase 0 reports scaled P-core and E-core counters separately. [Phase 1 report](REPORT.md) · [Vector regression log](laptop/pax-vec-test.log) · [Existing PAX suite](laptop/pax-existing-test.log)

The two count blockers are fixed and exercised by the regression schedule. The q0 gain is supported by the artifacts. The overlapping q1 ranges leave the scan-only performance result inconclusive. [Timing summary](laptop/summary.csv)

OCR delegation covered all 37 selected files with zero skipped. The review ran targeted SQL probes against the existing Phase 1 cluster and made no source changes. At the end of the review, the spinning probe backend, PID `165343` on port `15350`, was still running after cancellation and termination requests. The cluster was left running.

## Recheck on 2026-12-11

The three findings above are resolved for the cases checked. `EXPLAIN VERBOSE` completed under both planners. With the Postgres planner, the volatile projection took about 509 ms in both modes, confirming that the rewrite preserves it. ORCA already removes that projection in stock mode. The nested row-security regression keeps the scan stock, and all six ORC replay cases passed on the installed build.

### Remaining findings

1. **Resolved — The stock/vector equality test ran both sides with vectorization enabled.** `vec_exec.mode` is already `on` when the test creates `vec_stock`. The next assignment also sets `on` before creating `vec_vector`. The two `EXCEPT ALL` checks therefore do not establish stock/vector equality. Set `off` explicitly before creating `vec_stock`, then verify the source scan enters the region for `vec_vector`. [Comparison setup](../../../contrib/pax_storage/sql/vec_exec.sql#L104)

**Resolution:** `vec_stock` is now created with `vec_exec.mode=off`. An `EXPLAIN` of the exact `CREATE TABLE AS` used for `vec_vector` confirms `Custom Scan (Vectorized Region)`, and both `EXCEPT ALL` comparisons return zero.

2. **Resolved — The new ORC read list could make added-column defaults quadratic in the number of missing attributes.** Each missing entry fills from its index through `natts`. On an old micro-partition with several columns added later, the same suffix is filled repeatedly for every row. The former projected path filled one attribute at a time. Restore the single-attribute bound for projected reads and fill the suffix once for the all-column path. Both ORC group implementations use the new loop. [OrcGroup](../../../contrib/pax_storage/src/cpp/storage/orc/orc_group.cc#L233) · [OrcVecGroup](../../../contrib/pax_storage/src/cpp/storage/orc/orc_vec_group.cc#L92)

**Resolution:** projected reads now pass `index + 1` as the upper bound. The all-column read list stops at the first missing attribute, whose fill covers the remaining suffix once per row. Existing projected-default and `SELECT *` regression cases pass, as do all six ORC replay digests.

3. **Resolved — Batch count lacked an interrupt check between batches.** One `VecCount` call can consume the whole segment scan before returning to the executor. The stock scan checks for interrupts during tuple fetch. Add `CHECK_FOR_INTERRUPTS()` at a batch or group boundary, including the path that skips empty groups, so cancellation does not have to wait for the full scan. This finding is from source inspection. [Batch-count loop](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L484) · [Stock scan interrupt check](../../../src/backend/executor/execScan.c#L36)

**Resolution:** `VecCount` calls `CHECK_FOR_INTERRUPTS()` before every `VecNextBatch`, including empty batches. A 10 ms `statement_timeout` canceled the SF10 vector count in approximately 61 ms, and the same session successfully executed a following query. The probe is saved in `laptop/interrupt-check.log`.

The replay shows lower cost for the narrow and delete cases, while the stock SF10 SQL median remains about one second. The replay fixtures exercise `OrcGroup`, so they leave `OrcVecGroup` performance unmeasured. [ORC replay report](orc-replay/REPORT.md)

OCR delegation covered 40 selected files with zero skipped. The recheck ran targeted SQL probes and all six replay cases and inspected the latest regression logs. The vector schedule passed 3/3, and the wider PAX suite remains at 31/34. The recheck made no source changes.
