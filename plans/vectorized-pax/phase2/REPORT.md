# Vectorized PAX Phases 2–5 implementation report

Status: implemented and validated on the Phase 1 laptop cluster, 2026-12-12. The work is based on Phase 0 commit `e149a986055a8a5333f5907a59b58d24f9479cbd` plus the uncommitted Phase 1 changes.

## Implemented execution paths

### Phase 2: native aggregates and the second batch source

- `gpcontrib/arrow_kit/format/vec_kernel.{h,cc}` defines the source-neutral native `open/push/finish` engine over Arrow C batches. It supports `count(*)`, `count(column)`, `sum`, `avg`, `min`, and `max` for the planned integer, floating-point, date, and timestamp families.
- Ungrouped execution emits stock partial states. `avg(int2/int4)` uses the two-element `int8` array, floating averages use `{N,Sx,Sxx}`, and `avg/sum(int8)` call the stock serializer with an `Int128AggState`-compatible value.
- PAX reads only aggregate inputs. Empty inputs, all-null Arrow columns, null-only projections, temporal infinities, and NaN ordering are covered.
- `vec_exec.engine` accepts the default `native` engine. No Velox/DataFusion engine comparison is claimed.
- The same native engine is linked into datalake. The test-only `datalake_parquet_vec_agg` entry point runs Parquet `FormatReader.next_batch` batches through the engine and calls stock deserializers/finalizers for `int8` `avg`/`sum`. Direct results match stock, including a missing all-null field.
- This validates the second source at the batch/kernel boundary. It does not add planner integration for Iceberg tables: this branch's Iceberg AM still rejects ordinary `SELECT`, so there is no stock table-scan path to replace.

### Phase 3: filters and group skipping

- `access/vec_filter.{h,cc}` compiles supported expressions into three-valued masks: comparisons (including cross-width integers), `IN` with null semantics, null tests, boolean `AND`/`OR`/`NOT`, and constant `LIKE '%text%'`/`NOT LIKE` patterns.
- Supported conjuncts become a selection vector shared by scan, aggregation, grouping, and top-k. Unsupported scan-only conjuncts remain in the stock qual. Aggregate regions refuse an unsupported input qual instead of filtering at the wrong boundary.
- The full original predicate list is supplied to PAX sparse filtering before batch decoding. Existing file/group min/max skipping therefore remains active for vector filters.
- Localized text ordering and non-containment LIKE patterns stay stock. Deterministic string equality/grouping is supported independently of C-only ordering.

### Phase 4: grouped aggregation

- Direct-column keys use normalized fixed-width cells and owned string bytes. Nulls form one group; floating zero and NaN keys match PostgreSQL grouping behavior.
- Postgres partial aggregates are replaced directly. ORCA simple aggregates over a Motion are split into a vector partial region and stock final aggregate. The Motion remains responsible for redistribution.
- `VecHashAgg` emits keys and the same partial states as ungrouped execution.
- Repeated input spills use 16 hash-partitioned temporary `BufFile`s under `work_mem`. Forced-spill comparisons with 1,099 composite groups are exact under both planners.
- Current spill limitation: partitions are merged individually, but the existing `ReadGroup` API accumulates final groups. Recursive skew repartitioning and streaming final output remain follow-up work, so final group storage is not a strict `work_mem` bound. See `phase4/DESIGN.md`.
- Dictionary-coded aggregation was not enabled because the current adapter returns decoded strings. The measured string grouping regression below makes that the next profiling target.

### Phase 5: top-k and late materialization

- The matcher handles both `Limit -> Sort -> PAX` and `Limit -> Gather Motion -> Sort -> PAX`, including ORCA's explicit zero offset.
- The first pass reads only filters, sort keys, and an internal CTID column. A bounded native heap retains at most `LIMIT` winners per segment with PostgreSQL direction, null, and NaN ordering.
- The fetch pass uses PAX index fetching and the original snapshot. A selected row that fails visibility recheck raises an error rather than returning an incomplete result.
- Stock Motion/Sort/Limit nodes preserve global ordering and final count. Both planners and deleted-row cases are covered. See `phase5/DESIGN.md`.

## Measured results

Protocol: optimized build, three primaries, no mirrors, same-session `psql`, seven runs per block, first discarded. `timings.csv` contains all 280 samples; `summary.csv` contains the 40 median/min/max rows. Every shape was checked with vectorization off/on under each planner before timing. `plans.txt` records the actual plans. Table names are lowercase in the SQL harness.

Times below are medians in milliseconds, shown as **stock -> vectorized**.

| Phase | Shape | Postgres | ORCA |
| --- | --- | ---: | ---: |
| 2 | ClickBench q2 `sum`/`count`/`avg` | 34.901 -> 3.192 | 36.568 -> 3.484 |
| 2 | ClickBench q3 `avg(int8)` | 34.329 -> 1.933 | 31.702 -> 3.176 |
| 2 | ClickBench q6 `min`/`max` | 31.906 -> 1.978 | 33.878 -> 4.899 |
| 2 | SF10 multi-aggregate | 1966.244 -> 267.914 | 1992.378 -> 271.709 |
| 3 | ClickBench q1 filtered count | 25.235 -> 6.353 | 27.322 -> 5.683 |
| 3 | `CounterID` + date-range filter | 36.018 -> 8.620 | 37.726 -> 12.793 |
| 4 | `RegionID` grouped `count`/`avg` | 52.069 -> 16.125 | 51.361 -> 16.573 |
| 4 | `URL` grouped `count`/`avg` | 305.014 -> **396.671** | 336.834 -> **468.521** |
| 5 | Wide rows ordered by `WatchID`, limit 10 | 738.181 -> 352.959 | 752.442 -> 353.684 |
| 5 | Wide multi-key top-k | 748.757 -> 298.661 | 751.546 -> 301.387 |

The ungrouped SF10 aggregate is about 7.3x faster with either planner. Filtered count is 4.0x/4.8x faster. The selective predicate is 4.2x faster with Postgres and 3.0x with ORCA; this end-to-end delta is not attributed solely to group skipping because decoded-row filtering also changed.

Top-k is 2.1x to 2.5x faster on the one-million-row subset. The string `URL` grouping path is 1.30x slower with Postgres and 1.39x slower with ORCA, so Phase 4 is not a universal performance improvement. Native composite hashing and per-row key ownership need profiling before dictionary work is chosen.

## Verification artifacts

All paths below are relative to `phase2/laptop/`.

- `timings.csv`, `summary.csv`, `plans.txt`: raw benchmark data and plans.
- `pax-build.log`, `datalake-build.log`: final optimized builds.
- `pax-vec-test.log`: all four vector tests pass, including the original Phase 1 test and the new pipeline test.
- `fuzz.log`: ten deterministic iterations pass, 70 PAX query blocks plus Parquet comparisons.
- `datalake-direct.log`: Parquet native and stock results match exactly; the missing-field result is all null aggregates with count zero.
- `orc-replay.log`: all six ORC replay digests pass.
- `nonvec-build.log`: non-Arrow PAX build passes.
- `interrupt-check.log`: a 10 ms timeout cancels the vector aggregate and a subsequent `SELECT 1` succeeds.
- `pax-existing-test.log`: 31 of 34 existing PAX tests pass; the failures are the previously recorded environment-sensitive `cbdb_parallel`, `cluster`, and `db_size_functions` cases.
- `datalake-stock-test.log`: the stock Parquet regression cannot run in this local Arrow build because Snappy support was not compiled. The new path was instead verified with an uncompressed file as saved in `datalake-direct.log`. The expected regression file includes the new cases for a codec-complete build.

The fuzzer rounds floating sums because repeated stock ORCA executions already vary with Motion arrival order. It compares off/on within each planner and keeps exact comparisons for integer results, averages, min/max, filters, grouping, and unique-key top-k. ORCA simple floating `avg`/`sum` is deliberately not split into partial/final stages; those shapes retain stock aggregation.

## Reproduction

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PGPORT=15350 PGDATABASE=phase1

make -C /tmp/cb-phase1/src/contrib/pax_storage pax-vec-test
python3 plans/vectorized-pax/phase2/fuzz.py --iterations 10
python3 plans/vectorized-pax/phase2/benchmark.py
plans/vectorized-pax/phase1/orc-replay/run.sh
```

The benchmark rewrites its CSV and plan artifacts. The Parquet helper requires the test preload list `pax,datalake_fdw,datalake_fdw_dltest`; the saved cluster was restarted with that list before validation.
