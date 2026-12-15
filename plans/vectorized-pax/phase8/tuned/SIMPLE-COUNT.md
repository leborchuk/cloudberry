# Simple final count aggregation

## Eligibility and plan boundary

`VecAggregateRegion` accepts direct `AGGSPLIT_SIMPLE` plans for non-distinct `COUNT(*)` and `COUNT(column)`. These aggregates have the same `int64` state in partial and final execution, so the existing native count state can be emitted directly as the stock final result.

Simple `SUM` and `AVG` are also supported through catalog finalizers; see `SIMPLE-FINAL-AND-SELECTIVE.md`. Other simple aggregate types remain stock because their partial and final representations can differ. No partial/final stages or Motion nodes are added.

Q16 groups by the PAX distribution key, so both planners now produce:

```text
Limit
  -> Gather Motion 3:1
       -> Limit
            -> Sort
                 -> Custom Scan (Vectorized Region) on hits_pax_tuned
                      Operators: VecScan(pax) -> VecHashAgg(count)
                      Boundary: group keys and stock final aggregate states
```

The custom node replaces the complete `SeqScan + HashAggregate`; Gather, Sort, and Limit remain stock. Analyzed plans for both planners are in `q16-vector-explain.txt`.

## Single fixed-key optimization

The grouped engine has a specialized path for one direct fixed-width key and one `COUNT(*)` aggregate. It avoids constructing a `std::vector<Value>` key and one-row aggregate input arrays for every row. A direct value-to-group-index map updates the count while preserving normalized key semantics, null groups, work-memory spilling, and stock output states.

The generic grouped implementation remains in use for composite keys, computed keys, multiple aggregates, and text keys.

## COUNT(column) correctness fix

The new final-count regression exposed a null accounting bug in grouped one-row slices. Each slice inherited the parent Arrow array's null count, so `array.length - array.null_count` could be zero or negative even for a non-null row. The count fast path now adds `array.length` only when the current array has zero nulls; otherwise it checks validity per row.

The regression covers 3,000 final groups, null values, and 64kB spill behavior with zero differences in both `EXCEPT ALL` directions.

## Q16 results

Focused five-run benchmark with Odyssey and `work_mem=1GB`; hot is the minimum of runs two through five. Outputs match stock exactly.

| Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | ---: | ---: | ---: |
| Postgres | 54.433 | 13.683 | **3.98x** |
| ORCA | 56.050 | 16.383 | **3.42x** |

The full-suite local hot time is **13.932 ms**. The full-scale projection changes as follows:

| Previous projected | Current projected | 2x CH target | Previous additional speedup | Current additional speedup |
| ---: | ---: | ---: | ---: | ---: |
| 2.808s | 0.760s | 0.122s | 23.02x | **6.23x** |

Published DataFusion q16 is 0.115s, so the current projection is **6.61x** away from that reference. Raw samples are in `simple-count-benchmark-timings.csv`.

## Overall result at the simple-count stage

- Hot geometric-mean ratio: **18.03x -> 9.19x**.
- Combined ratio: **13.06x -> 7.59x**.
- Queries within 2x ClickHouse: **6/43**.

## Verification

- All four vector regressions pass, including final `count(*)`/`count(column)` states and spill coverage.
- Randomized correctness: 120 PAX shapes plus Parquet comparisons pass.
- Full ClickBench: 172 successful outputs, 516 samples, and all 14 deterministic checks pass.
- Existing PAX suite: 31/34; only the known `cbdb_parallel`, `cluster`, and `db_size_functions` failures remain.
