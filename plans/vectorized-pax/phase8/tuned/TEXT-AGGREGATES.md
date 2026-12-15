# Generalized text predicates and aggregates

## Executor behavior

Deterministic text equality and simple case-sensitive `%literal%` LIKE are now available to aggregate regions and selective scans as well as fused top-k. Text ordering, complex LIKE patterns, and nondeterministic collations retain their existing restrictions. A precomputed Boyer–Moore experiment was slower in this workload and was removed; substring evaluation continues to use zero-copy `std::string_view::find`.

The planner now uses three generalized replacements, in priority order:

1. Existing direct partial aggregates become `VecScan -> VecFilter -> VecAgg/VecHashAgg`.
2. Existing sort/limit shapes become `VecScan -> VecFilter -> VecTopK`.
3. If neither applies and the estimated filtered input is at most 512 rows, the PAX `SeqScan` becomes selective `VecScan -> VecFilter`, with stock operators above the Arrow-to-slot boundary.

The selective fallback introduces no new execution stage. The same 512-row ceiling lets grouped aggregates bypass the fixed-width/string reduction-ratio gate when the absolute input is small. High-cardinality string grouping remains protected by the 40x reduction gate.

`grpColIdx` is now validated against the child scan target list rather than incorrectly being required to equal the aggregate output position. This fixes ORCA q22, where SearchPhrase is child column 2 and partial output column 1.

## Collation-aware text min/max

`min(text)` and `max(text)` are supported by native aggregate states:

- comparisons call PostgreSQL `varstr_cmp` with the aggregate input collation;
- Arrow input bytes are read directly without constructing a datum per row;
- only a new winning value is copied into owned state storage;
- group merging uses the same collation;
- spill records include the winning text and its length;
- partial output emits a stock text transition value.

Empty inputs emit null, matching stock aggregation.

## Q22 plans

Postgres has no direct partial aggregate in this query. It preserves the stock GroupAggregate and text `MIN` above a selective vector scan:

```text
GroupAggregate
  Group Key: searchphrase
  -> Sort
       -> Redistribute Motion 3:3
            -> Custom Scan (Vectorized Region) on hits_pax_tuned
                 Operators: VecScan(pax) -> VecFilter
                 Boundary: Arrow->TupleTableSlot
```

ORCA already has a direct partial aggregate, so the entire scan/partial boundary is replaced:

```text
Finalize HashAggregate
  -> Redistribute Motion 3:3
       -> Custom Scan (Vectorized Region) on hits_pax_tuned
            Operators: VecScan(pax) -> VecFilter -> VecHashAgg(min, count)
            Boundary: group keys and stock partial aggregate states
```

Both plans produce exactly the stock result. Full analyzed plans are in `q22-vector-explain.txt`.

## Focused q21–q23 benchmark

Five executions per configuration with Odyssey and `work_mem=1GB`; hot is the minimum of runs two through five. All outputs match stock exactly.

| Query | Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | --- | ---: | ---: | ---: |
| q21 | Postgres | 56.842 | 40.435 | **1.41x** |
| q21 | ORCA | 60.331 | 41.956 | **1.44x** |
| q22 | Postgres | 61.935 | 41.820 | **1.48x** |
| q22 | ORCA | 66.183 | 46.290 | **1.43x** |
| q23 | Postgres | 122.402 | 82.308 | **1.49x** |
| q23 | ORCA | 127.466 | 89.345 | **1.43x** |

Raw samples are in `text-aggregate-benchmark-timings.csv`; reproduction is `python3 plans/vectorized-pax/phase8/tuned/text_aggregate_benchmark.py`.

## Full-suite result

| Query | Previous projected (s) | Current projected (s) | 2x CH target (s) | Additional speedup |
| --- | ---: | ---: | ---: | ---: |
| q21 | 1.710 | 0.977 | 0.142 | **6.88x** |
| q22 | 1.815 | 0.960 | 0.050 | **19.20x** |
| q23 | 2.501 | 1.966 | 0.188 | **10.46x** |

Q22's remaining multiplier dropped from **36.30x to 19.20x**. Its local hot time is **38.209 ms**. Reaching published DataFusion q22 time of 0.284s requires another **3.38x** from the current projection.

Overall projection at the text-aggregation stage:

- Hot geometric-mean ratio: **18.03x -> 10.47x**.
- Combined ratio: **13.06x -> 8.43x**.
- Queries within 2x ClickHouse: **4/43**.

## Verification

- All four vector regressions pass, including ungrouped LIKE VecAgg, forced one-stage aggregation over selective VecFilter, text min/max with UTF-8/default collation, and grouped text-state spilling.
- Randomized correctness: 120 PAX shapes plus Parquet comparisons pass.
- Full ClickBench: 172 successful outputs, 516 samples, and all 14 deterministic checks pass.
- Existing PAX suite: 31/34; only the known `cbdb_parallel`, `cluster`, and `db_size_functions` failures remain.
