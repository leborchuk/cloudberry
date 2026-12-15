# Grouped vector partial aggregation

## Implementation and plan boundary

`VecAggregateRegion` now accepts grouped `AGGSPLIT_INITIAL_SERIAL` aggregates directly over a PAX `SeqScan`. It replaces the existing scan and partial `HashAggregate`/`Streaming Partial HashAggregate` with one `Custom Scan (Vectorized Region)` containing `VecScan`, an optional `VecFilter`, and `VecHashAgg`.

The custom node emits group keys followed by the same stock partial transition values as the replaced aggregate. Existing redistribution, final aggregation, `HAVING`, sorting, and limits remain unchanged. The rewrite does not split `AGGSPLIT_SIMPLE`, add local aggregation, or add another Motion. Grouped distinct, unsupported grouping sets, and unsupported input expressions remain stock.

Group keys and computed aggregate inputs use the existing expression compiler. Custom target-list expressions resolve all `OUTER_VAR` references back to base relation columns, including computed inputs used by parent `ORDER BY` expressions.

Deterministic-collation text `=`, `<>`, and `IN` filters are accepted only for aggregate regions. This preserves byte-wise PostgreSQL equality semantics without enabling the previously measured slow text-filtered `VecTopK` shapes. Ordering, `LIKE`, and nondeterministic collations retain their existing restrictions.

## Profitability and memory

Grouped replacement requires an estimated local input/output row reduction of at least:

- **4x** for fixed-width keys;
- **40x** for string keys, reflecting their hashing and owned-byte costs.

These gates retain the measured q08, q13, and q36 wins while leaving high-cardinality URL/Title grouping stock. The rule uses operator shape and key types, with no query-name checks.

The grouped hash table spills into 16 hash partitions when its approximate state budget reaches `work_mem`. During finalization:

- a partition that exceeds the budget is recursively repartitioned with a new hash seed;
- merged groups are written to a result workfile instead of accumulated in a whole-result `final_groups` vector;
- `ReadGroup` reads one merged group at a time from that file;
- Cloudberry workfile limits are enforced through `BufFileCreateTemp`.

The budget covers approximate group metadata, keys, and native states. It is not a strict cap on every backend allocation or on a single oversized key.

## Q28 replacement plan

Postgres and ORCA both produce the intended q28 shape. Postgres example:

```text
Limit
  -> Gather Motion 3:1
       -> Limit
            -> Sort
                 -> Finalize HashAggregate
                      Group Key: counterid
                      Filter: count(*) > 100000
                      -> Redistribute Motion 3:3
                           Hash Key: counterid
                           -> Custom Scan (Vectorized Region) on hits_pax_tuned
                                Operators: VecScan(pax) -> VecFilter -> VecHashAgg(avg, count)
                                Boundary: group keys and stock partial aggregate states
```

The plan returns exactly the stock result. Full analyzed plans for both planners are preserved in `q28-vector-explain.txt`.

## Focused benchmark

Odyssey session pooling, tuned PAX, and `work_mem=1GB`. Five executions per configuration; hot is the minimum of runs two through five. All outputs match stock exactly.

| Query | Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | --- | ---: | ---: | ---: |
| q08 | Postgres | 16.044 | 5.334 | **3.01x** |
| q13 | ORCA | 44.854 | 18.764 | **2.39x** |
| q28 | Postgres | 109.691 | 63.009 | **1.74x** |
| q28 | ORCA | 127.479 | 65.000 | **1.96x** |
| q36 | Postgres | 70.645 | 49.793 | **1.42x** |

Q28 improved after allocation-free UTF-8 length evaluation and direct aggregate-state updates. The string implementation and independent q24 measurements are documented in `STRINGS.md`.

Raw samples are in `grouped-benchmark-timings.csv`; reproduction is `python3 plans/vectorized-pax/phase8/tuned/grouped_benchmark.py` with the normal tuned environment.

## Full ClickBench result at the grouped aggregation stage

The final suite has 172 successful stock/vector outputs, 516 timing samples, and all 14 deterministic tie-breaker checks. Grouped plan changes relative to the arithmetic baseline are q08, q13, q28, and q36; q24 additionally uses the string-filtered VecTopK path described in `STRINGS.md`.

| Query | Previous projected time (s) | Current projected time (s) | 2x ClickHouse target (s) | Additional speedup needed |
| --- | ---: | ---: | ---: | ---: |
| q08 | 0.237 | 0.126 | 0.028 | 4.50x |
| q13 | 1.800 | 0.928 | 0.162 | 5.73x |
| q28 | 3.585 | 1.736 | 0.096 | 18.08x |
| q36 | 3.690 | 2.405 | 0.098 | 24.54x |

Overall hot geometric-mean ratio improves from **11.31x to 10.47x**, and the combined ratio from **8.97x to 8.43x**. Four queries meet the 2x target in this full run. Q05 is at 0.129s projected versus its 0.114s target; its earlier focused distinct benchmark remains valid, but the current full-suite projection does not count it as meeting the target.

See `RESULTS.md` and `per-query.csv` for every query. The final raw plans, outputs, timings, and deterministic checks are in `grouped/`.

## Correctness verification

- All four vector regression tests pass. The grouped regression covers deterministic default-collation filters, computed inputs and ordering, 2,682 exact groups under 64kB `work_mem`, recursive spilling, and forced workfile-limit failure.
- A separate 275,494-group URL spill comparison also returned zero differences in both `EXCEPT ALL` directions.
- Randomized correctness: 120 PAX shapes plus Parquet comparisons pass.
- The existing PAX suite is 31/34; only the known environment-sensitive `cbdb_parallel`, `cluster`, and `db_size_functions` tests fail.
- Full ClickBench stock/vector outputs match under both planners.
