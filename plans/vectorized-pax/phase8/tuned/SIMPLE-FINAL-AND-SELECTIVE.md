# Simple final aggregates and selective aggregate scans

## Native simple final states

Direct `AGGSPLIT_SIMPLE` plans now support non-distinct count, sum, and average. The engine marks the output boundary as stock final aggregate states.

Finalization uses the existing native states plus catalog finalizers:

- integer sums use the native `int64` sum;
- `sum(bigint)` calls `numeric_poly_sum` with an `Int128AggState`-compatible value;
- integer averages call `int8_avg` with a two-element `bigint[]` or `numeric_poly_avg` with the internal int128 state;
- floating averages call `float8_avg` with `{N,Sx,Sxx}`;
- floating sums use their native float states;
- empty inputs return null for sum/average, and zero for count.

Regressions cover all integer and floating types, 3,000 groups under 64kB `work_mem`, and empty inputs. Direct fixed-width simple aggregates do not use the partial-aggregation reduction gate. Direct string keys retain the 40x gate; computed string keys use 8x.

## Selective scans beneath stock aggregates

Many requested plans redistribute before the final aggregate. Replacing them with `VecHashAgg` would require a new partial/final split, which is outside the allowed architecture. These plans instead use:

```text
stock HashAggregate
  -> Redistribute Motion
       -> Custom Scan (Vectorized Region)
            Operators: VecScan(pax) -> VecFilter
            Boundary: Arrow->TupleTableSlot
```

The final aggregate, Motion, sort, and limit remain stock. The selective scan is limited to 512 estimated rows generally, or 262,144 rows inside aggregate plans. Only direct-column projections are accepted. This keeps q25–q27 and CASE-based q40 stock.

The tested native finalizers are used for direct simple plans; q31–q42 use selective filtering beneath their existing stock final aggregates.

## Q29 computed string grouping

Q29 now uses `VecScan -> VecFilter -> VecHashAgg(avg,count,min)` under both planners. Computed string keys use an 8x reduction gate, while direct string keys retain the 40x gate. Q29's estimated reduction is about 11.8x, so it is eligible.

Current result is **parity**: approximately 1.20s vector versus 1.22–1.26s stock in the same suite. It receives no projected speedup. Regexp evaluation remains the dominant cost.

## Q31–Q32

| Query | Direct stock (ms) | Current local (ms) | Previous projected (s) | Current projected (s) | Additional speedup |
| --- | ---: | ---: | ---: | ---: | ---: |
| q31 | 44.289 | **18.138** | 1.138 | 0.466 | **3.59x** |
| q32 | 47.006 | **26.723** | 1.756 | 0.998 | **5.49x** |

Both queries use selective `VecFilter` beneath the stock final aggregate and preserve exact outputs.

## Q41–Q43

| Query | Direct stock (ms) | Current local (ms) | Current projected (s) | 2x CH target (s) | Result |
| --- | ---: | ---: | ---: | ---: | --- |
| q41 | 43.172 | **16.371** | 0.019 | 0.032 | **Target met** |
| q42 | 38.580 | **16.302** | 0.023 | 0.024 | **Target met** |
| q43 | 53.886 | 34.228 | 0.039 | 0.022 | 1.79x additional |

Q41 and q42 use selective `VecFilter` with their existing min/max pruning. Q43 remains stock because its scan projection contains computed `date_trunc`. An experimental computed-projection evaluator caused a backend failure and was removed. No computed-slot evaluator is retained.

## Overall result

- Hot geometric-mean ratio: **18.03x -> 8.89x**.
- Combined ratio: **13.06x -> 7.40x**.
- Queries within 2x ClickHouse: **5/43**.

## Verification

- All four vector regressions pass, including integer/floating simple finalization and spill coverage.
- Randomized correctness: 120 PAX shapes plus Parquet comparisons pass.
- Full ClickBench: 172 successful outputs, 516 samples, and all 14 deterministic checks pass.
- Existing PAX suite: 31/34; only the known `cbdb_parallel`, `cluster`, and `db_size_functions` failures remain.
