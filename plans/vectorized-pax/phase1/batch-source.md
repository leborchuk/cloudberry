# Phase 1 batch-source and region interface

## Scope

Phase 1 replaces an eligible PAX `SeqScan` in the finished plan with a `CustomScan` named `Vectorized Region`. The initial region contains `VecScan`; stock projection, quals that were not pushed into PAX, aggregation, motions, and the coordinator remain outside it. A vectorized ungrouped count is added only after scan-only results match the row path.

`vec_exec.mode` is `off`, `explain`, or `on`. `explain` keeps the stock plan and reports matching/refusal information. `on` performs the rewrite. The planner hook wraps the previous hook or `standard_planner`, so both Postgres planning and ORCA are covered.

The first matcher accepts a plain PAX `SeqScan` in a SELECT with no parameter dependency, join/rescan ancestor, row mark, security qual, dynamic scan, or parallel worker. Runtime-filter consumers are outside this initial scope. Projected types must be supported by both the PAX batch converter and the shared Arrow decoder. Everything else remains stock.

## Source-neutral ABI

A source has this lifecycle:

```text
open(relation/source state, snapshot, projection, filters)
next_batch() -> ArrowSchema + ArrowArray + row count
fetch(rowids) -> ArrowSchema + ArrowArray       (reserved for phase 5)
close()
```

`next_batch()` returns a struct array whose children follow the requested projection order. An empty projection is valid and carries only a row count. End of input is explicit and distinct from an empty batch. `close()` is idempotent and cannot raise a C++ exception into PostgreSQL.

A PAX batch is one ORC group. Its future row identifier is the micro-partition block number plus the row offset within that micro-partition. The `fetch()` contract must preserve the query snapshot and recheck visibility if a concurrent reorganization could move a row. This phase defines that requirement but does not implement `fetch()`.

A datalake source maps directly to its existing `FormatReader`: `open_reader` supplies source state, snapshot/visibility handling, projection, and optional filters; `next_batch` already returns the same Arrow C interface; `close` finishes the reader. Its row identifier for a future `fetch()` is file, Parquet row group, and row offset. Datalake execution is not integrated in Phase 1.

## PAX implementation boundary

The existing group-to-column conversion in `storage/vec/` is reused without the out-of-tree vector executor, Arrow dataset registry, or vector slot implementation. A new PAX source owns the existing table reader and its snapshot, projection, sparse filters, visibility maps, and micro-partition iterator.

Arrow owns each exported batch until all rows have crossed the boundary. The shared Arrow kit provides the vmem-tracked memory pool, C-ABI exception guards, and pure-C Arrow-to-Datum checks and decoding. The region clears and stores a normal virtual slot for each row. Text and other by-reference values are copied into the current per-tuple context before the batch is released.

PAX C++ exceptions are caught at the source ABI. PostgreSQL errors raised while constructing slots stay in C code. No Arrow thread pool or background worker is used.

## Verification

Scan-only validation compares stock and vectorized results under both planners for empty tables, nulls, fixed-width values, strings, dates/timestamps, projections, stock quals, deleted rows, and missing columns after ALTER TABLE. EXPLAIN shows the region and its operator chain. Vectorized count must return the same `int8` partial count through the stock Gather Motion and final aggregate, including an empty input and all-null `count(column)` cases.

The Phase 0 SF10 and ClickBench `count(*)` harness supplies the timing comparison. The ordinary PAX regression suite remains the compatibility gate for a build with vectorization disabled and for stock execution with it enabled.
