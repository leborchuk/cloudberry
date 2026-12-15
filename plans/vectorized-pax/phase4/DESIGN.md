# Phase 4 vectorized GROUP BY design

## Scope

The region replaces a supported partial `HashAggregate` or `Streaming Partial HashAggregate` over a PAX scan. It emits the group keys followed by stock-compatible partial transition values. Redistribute/Gather Motion and final aggregation remain stock. Both Postgres partial aggregates and ORCA simple aggregates converted to partial/final form use this representation.

The first implementation accepts direct column group keys and the Phase 2 aggregate set. It rejects grouping sets, distinct/ordered/filtered aggregates, expression keys, runtime-filter targets, and nondeterministic string collations. Null keys form one group. Floating-point zeroes are normalized and NaNs use one canonical key, matching PostgreSQL grouping semantics.

## Layout and kernels

A batch carries only grouping and aggregate input columns, plus an optional selection mask from VecFilter. Fixed-width keys occupy 64-bit normalized cells. Text/varchar/char keys own their bytes in the group table. A composite hash combines null markers, key types, fixed-width values, and string bytes. Equality uses the normalized representation.

Each group owns a vector of native aggregate states. The ungrouped and grouped paths share the state update and partial-state emission functions. Integer sums use the stock transition representation, floating averages use the stock `{N, Sx, Sxx}` update, and `int8` average/sum states go through the catalog serialization function.

## Memory and spill

Group metadata and owned key/state storage count against `work_mem`. Once the configured budget is reached, groups are partitioned by hash and written to temporary `BufFile`s. Each spilled record contains a complete key and all native states. Input continues with an empty in-memory table, which is flushed whenever it reaches the budget.

At finish, the remaining table is flushed and one partition at a time is merged. A partition that exceeds the group budget is recursively repartitioned with a new hash seed. Merged groups are written to a result workfile and read back one at a time through the existing `ReadGroup` executor API, so finalization does not retain a whole-result group vector. Temporary files are closed on normal completion and released with the query on error.

Validation covers many small partitions with a small `work_mem`, recursive skew handling, streamed output, and workfile-limit enforcement. Correctness comparisons run with both planners and vectorization off/on.

## Dictionary decision

The current PAX vector adapter returns decoded Arrow strings. Dictionary-coded aggregation is therefore deferred until the adapter exposes a dictionary array with stable codes and a zero-copy dictionary. The grouped implementation deliberately keys an independent `VecValue` representation so dictionary codes can become another fixed-width key encoding without changing the planner or final-state ABI. Phase 4 timing will determine whether that adapter work is required; it is not assumed beneficial before measurement.
