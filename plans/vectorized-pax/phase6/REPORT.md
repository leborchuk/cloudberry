# Vectorized PAX Phase 6 implementation report

Status: revised after the Phase 0–6 review, 2026-12-13. The executor now uses narrow eligibility: it replaces existing fused operations and otherwise preserves the stock plan. Earlier Phase 6 measurements and the pre-review full-suite artifacts are retained for comparison.

## Current execution eligibility

- **Ungrouped partial aggregates** over a direct PAX scan can use `VecAgg`, with supported filters and expression inputs. Count, sum, average, min, and max retain stock partial-state emission and finalization.
- **Supported top-k** can use `VecTopK` with CTID late materialization. Direct and supported expression sort keys are covered.
- **Selective scan execution:** scan-only execution generally stays stock. Small selective scans can use `VecScan + VecFilter` beneath stock operators, including larger scans inside aggregate plans; computed projections such as CASE remain stock.
- **Grouped aggregation initially stayed stock in Phase 6.** Phase 8 later enabled profitable direct partial `VecHashAgg` replacement with recursive spilling and streamed final-group output. Existing Motion and final aggregation remain unchanged; no local partial stage is added. See `phase8/tuned/GROUPED.md`.
- **Phase 6 distinct aggregation stayed stock.** Direct distinct sets had no strict memory bound. Phase 8 later added exact, memory-bounded direct distinct aggregation; see `phase8/tuned/DISTINCT.md`. Grouped and multi-distinct `TupleSplit` shapes remain stock.
- **ORCA aggregate splitting stays stock.** No new partial/final stages are introduced. Phase 8 later enabled direct simple non-distinct count, sum, and average with stock final states; other simple aggregate types remain stock.

This preserves the demonstrated ungrouped and fused top-k wins while removing the q24 scan-only regression and the q33 additional-aggregation regression.

## Review correctness fixes

- `bpchar` is refused by filters, expression compilation, grouping keys, distinct keys, and top-k. Its padded Arrow representation remains confined to the stock slot boundary. Regression coverage checks equality, length, grouping, distinct, and ordering with `x`, `xy`, and `xyz` stored in `char(4)`.
- Spill merge releases each `BufFile` through a reference and nulls its pointer immediately after `BufFileClose`. Error cleanup cannot close an already released file again.
- The direct Parquet aggregate bridge requires Arrow format `l` (signed int64) before configuring an `INT8OID` kernel. Narrower integer files are rejected explicitly instead of being read as eight-byte elements.
- Plain group keys use the existing `grpColIdx` mapping; computed keys no longer share that path. The q41 type-swap defect is covered by a two-key regression and the full-suite deterministic check.

## Measurements

The [full-suite result](clickbench/RESULTS.md) covers all 43 official Cloudberry queries on the one-million-row PAX subset under both planners with vectorization off/on. The [pre-review result](clickbench/before-review/RESULTS.md) is preserved separately.

Post-fix results:

- Postgres total hot time improves from 5789.658 to 5183.493 ms, a **10.5% reduction**. Geometric-mean per-query speedup is **1.31x**.
- ORCA total hot time changes from 5870.972 to 5917.339 ms, a **0.8% increase**. Geometric-mean per-query speedup is **1.25x**.
- Q24 is at parity: **1.02x** with both planners. Q33 is **1.04x with Postgres** and **1.06x with ORCA**.
- All 43 queries are validated: 38 official outputs match byte-for-byte under both planners, and the other five match deterministic variants with explicit tie-breakers.

The [q33 analysis](clickbench/q33-analysis.md) records why inserting local aggregation was wrong for nearly unique keys: the region emitted 337015 rows from 337015 inputs, widened Motion tuples from 16 to 40 bytes, and spilled about 58.6 MiB in each direction before the stock final aggregate. That rewrite has been removed, and q33 now retains its stock HashAggregate and Seq Scan with `vec_exec.mode=on`.

The initial Phase 6 selected-shape measurements remain in `phase6/laptop/`. They describe the superseded broader implementation and should not be used as the current eligibility contract.

The [published-result projection](projection/RESULTS.md) maps these local gains onto the published Cloudberry baseline as a scenario. It reaches only 3/43 queries within 2x ClickHouse and projects a 10.68x Combined ratio, so the remaining per-query multipliers and required operator work are recorded there.

## Parallelism status

No intra-segment threads were added. The shared Arrow memory pool documents that vmem accounting is backend-thread-only, and the local Phase 0 report explicitly leaves parallelism as an unmeasured workstream. Segments-per-host and `enable_parallel` still need target-machine measurements under workstream B.

## Verification artifacts

Paths below are relative to `phase6/laptop/` unless noted.

- `pax-vec-test.log`: all four vector regression tests pass, including narrowed-plan, `bpchar`, two-key, expression, and top-k coverage.
- `fuzz.log`: ten deterministic iterations pass, 120 PAX query blocks plus direct Parquet comparisons.
- `pax-build.log`, `datalake-build.log`, `nonvec-build.log`: optimized Arrow builds and the non-Arrow PAX build.
- `orc-replay.log`: all six ORC replay digests pass.
- `pax-existing-test.log`: 31 of 34 existing PAX tests pass; the failures remain the environment-sensitive `cbdb_parallel`, `cluster`, and `db_size_functions` cases.
- `clickbench/timings.csv`, `clickbench/summary.csv`, `clickbench/plans.txt`, and `clickbench/results.json`: full-suite raw samples, plans, outputs, and errors.
- `clickbench/deterministic-results.json`: explicit tie-breaker checks for outputs whose official ordering is underspecified.

## Reproduction

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PGPORT=15350 PGDATABASE=phase1

make -C /tmp/cb-phase1/src/contrib/pax_storage pax-vec-test
python3 plans/vectorized-pax/phase2/fuzz.py --iterations 10
python3 plans/vectorized-pax/phase6/clickbench/run.py
python3 plans/vectorized-pax/phase6/clickbench/validate_ties.py
python3 plans/vectorized-pax/phase6/clickbench/summarize.py
plans/vectorized-pax/phase1/orc-replay/run.sh
```

The full-suite harness rewrites its CSV, JSON, plan, and result artifacts. The Parquet helper requires the test preload list `pax,datalake_fdw,datalake_fdw_dltest`.
