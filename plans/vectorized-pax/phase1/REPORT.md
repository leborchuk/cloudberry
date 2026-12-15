# Phase 1 batch scan and vectorized count: results

## Summary

Phase 1 now has a working, opt-in vectorized execution path for eligible PAX scans. It supports:

- `Custom Scan (Vectorized Region)` under both Postgres planning and ORCA.
- `VecScan(pax)`, with one Arrow batch per ORC group and conversion to ordinary virtual slots at the region boundary.
- `VecAgg(count)`, which sums `RecordBatch::length` on each segment and returns one `int8` partial count per segment.
- `vec_exec.mode = off | explain | on`.
- Stock quals and projection outside the region, stock Gather Motion and final aggregation, and exact stock/vectorized results.

On TPC-H SF10, batch `count(*)` takes about **62 ms instead of about 1.0 second**, a roughly **16x** improvement on this three-segment laptop cluster. The smaller ClickBench q0 case improves by **11.3x** with the Postgres planner and **4.9x** with ORCA. All q0/q1 results match the stock executor exactly.

## Measured latency

Values are medians over runs 2–7 in a warmed session, with min–max in parentheses. Stock and vectorized blocks alternate for each query and planner.

| Dataset and query | Planner | Stock `vec_exec=off` | Vectorized `vec_exec=on` | Speedup |
| --- | --- | ---: | ---: | ---: |
| SF10 q0 `count(*)` | Postgres | 1003.80 ms (988.90–1094.88) | 61.79 ms (60.53–64.26) | 16.2x |
| SF10 q0 `count(*)` | ORCA | 1012.56 ms (967.34–1030.54) | 63.36 ms (61.17–66.83) | 16.0x |
| ClickBench q0 `count(*)` | Postgres | 30.14 ms (21.46–31.88) | 2.68 ms (2.14–3.58) | 11.3x |
| ClickBench q0 `count(*)` | ORCA | 33.06 ms (26.39–35.96) | 6.78 ms (3.90–7.55) | 4.9x |
| ClickBench q1 filtered `count(*)` | Postgres | 25.25 ms (19.91–28.50) | 21.78 ms (16.49–29.51) | 1.16x |
| ClickBench q1 filtered `count(*)` | ORCA | 29.13 ms (26.15–35.05) | 33.68 ms (26.59–42.92) | 0.87x |

Exact results:

- SF10 q0: 59,986,052.
- ClickBench q0: 1,000,000.
- ClickBench q1: 14,174.

Q1 is scan-only: the filter and partial aggregate still run through the stock executor, so its timing is expected to remain in the tens of milliseconds. The q1 samples overlap substantially and do not support a performance conclusion beyond that structural observation. The large q0 improvement comes from removing per-row slot conversion and stock aggregate dispatch, not from metadata-only counting; the PAX batch reader still reads and converts the chosen anchor column.

The raw 84 timing rows and 12 summaries are in `timings.csv` and `summary.csv`. The plans in `plans.txt` show `VecScan(pax) -> VecAgg(count)` for q0 and scan-only `VecScan(pax)` for q1.

## Implementation

The planner hook examines the finished plan tree and replaces eligible PAX scans or partial-count regions with a `CustomScan`. It handles Postgres's existing partial aggregate directly and converts ORCA's simple root aggregate into the corresponding final/combine aggregate above Gather Motion.

The batch reader reuses the existing PAX micro-partition iterator, sparse filters, visibility maps, and column conversion code. The old out-of-tree vector executor, Arrow dataset registry, and vector slot implementation are no longer built.

The shared `gpcontrib/arrow_kit` contains:

- The vmem-tracked Arrow memory pool.
- The Arrow-to-PostgreSQL schema checks and pure-C value decoder.
- The C/C++ exception and error guards used by both extensions.
- Unix-epoch and PostgreSQL-epoch temporal conversion support, including infinite dates/timestamps.

The executor keeps each exported Arrow array and schema alive until its last row is decoded, then releases them. A query-context cleanup callback releases them after an error or cancellation as well. Batch count checks for interrupts before every batch request, including empty groups. The scan descriptor retains its existing PAX resource cleanup.

The matcher conservatively refuses joins, rescans, dynamic scans, parallel scans, parameterized scans, system columns, row marks, statements with row security, unsupported projected types, and non-UTF-8 text. Filtered count remains scan-only; it never applies `VecAgg` before a qual or removes a volatile child target expression.

## Correctness verification

The dedicated `pax_vec_schedule` passes all three tests. It verifies:

- `Custom Scan (Vectorized Region)` and terminating `EXPLAIN VERBOSE` output under both planners.
- Exact stock/vectorized `EXCEPT ALL` results in both directions, with the stock copy explicitly built using `vec_exec.mode=off` and the vector source plan verified.
- Preservation of volatile `nextval` side effects when batch count is refused.
- Direct and nested row-security statements remaining on stock scans under both planners.
- Empty input and all-null counts.
- Fixed-width, text, date, timestamp, and timestamp-with-time-zone values.
- Multiple groups and a fully deleted leading group followed by a live group.
- Partitioned input and ORCA's dynamic-scan refusal.
- Missing-column text, temporal, and bpchar defaults on old files, including infinities.
- `octet_length(char_value)` preservation for bpchar.
- Generic-parameter and join refusals.
- Backend reuse after division by zero and query-context cleanup; batch-count cancellation is covered by `laptop/interrupt-check.log`.

The final regression log is `pax-vec-test.log`.

The existing PAX suite completed with 31 of 34 tests passing. The failures are `cbdb_parallel`, `cluster`, and `db_size_functions`; `cbdb_parallel` includes expected two-segment plans while this cluster has three segments. These results are retained in `pax-existing-test.log` and are separate from the new vector regression schedule.

## Build verification

- Vector-enabled `--enable-pax --enable-vec-exec` build and install pass.
- Default `--enable-pax` build without Arrow passes.
- Out-of-tree datalake and dltest build and install pass with Arrow and Parquet 20.0.0.
- The shared kit builds into a separate output directory and rebuilds when its sources change.
- Autoconf 2.69 generates `configure`; `USE_VECTORIZATION` is added to `pg_config.h.in` without unrelated header changes.

Relevant logs are in `configure.log`, `build.log`, `pax-build.log`, `nonvec-*.log`, and `datalake-*.log`.

## Phase 0 interpretation after correction

Phase 0 showed that PAX and AOCO were tied on SF10, not that PAX had a general `count(*)` storage penalty. Its profiles attributed 44.09% of PAX P-core samples to storage row glue and 50.24% to the stock executor and aggregate, which motivated batching.

The earlier counter analysis was also corrected: P-core and E-core perf values are scaled by different enablement times and are no longer summed into combined IPC or cache-miss ratios. [capture-summary.csv](../phase0/laptop/capture-summary.csv) keeps them separate and marks them scaled. Task-clock and the P-core flamegraphs remain the valid profiling evidence.

## Current position and remaining work

Phase 1 demonstrates a real batch path and a large q0 improvement with exact results. It is not yet a general vectorized engine. The following remain outside this phase's implementation:

- Vectorized filters and group skipping.
- `avg`, `sum`, `min`, and `max` with their required partial-state representations.
- The datalake batch source.
- Grouped aggregation, late materialization, top-k, and the remaining ClickBench query classes.
- Full ClickBench, SF100, cold runs, and published-machine-class baselines.

Phase 1's evidence supports continuing to ungrouped aggregates and filters, while keeping q1 and all unsupported plan shapes on the stock path.
