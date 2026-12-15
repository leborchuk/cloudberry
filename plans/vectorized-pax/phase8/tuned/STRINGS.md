# String filtering, UTF-8 length, and late materialization

## Implementation

### Zero-copy filtering

Arrow text values in `vec_filter.cc` now use `std::string_view` backed directly by the Arrow data buffer. Constants retain owned strings. Equality, ordering, `IN`, and substring evaluation use the view instead of copying every row into a `std::string`.

Simple case-sensitive `%literal%` LIKE and NOT LIKE patterns use `std::string_view::find`. Deterministic database collations are accepted in fused `VecTopK`, aggregate regions, and selective scans; complex patterns and nondeterministic collations retain stock execution. Equality-filtered top-k remains restricted, so q25–q27 retain their stock plans. Generalized text aggregation is described in `TEXT-AGGREGATES.md`.

Winning CTIDs are sorted numerically before late materialization, grouping fetches by PAX block and tuple offset. The stock `Sort/Limit` above the region still determines output order.

### String length

`length(text)` and `length(varchar)` no longer allocate a string for every input row in aggregate or top-k expression evaluation. The implementation:

- reads bytes directly through Arrow offsets;
- scans eight bytes at a time for the ASCII high-bit mask;
- returns the byte length immediately for ASCII strings;
- uses `pg_mbstrlen_with_len` for strings containing multibyte characters;
- updates count, count-distinct, sum, average, min, and max states directly instead of constructing one-row Arrow arrays.

The same allocation-free expression path is used by length-based top-k keys. UTF-8, nulls, empty strings, and null ordering are covered by regressions.

## Focused measurements

Independent five-run batches use Odyssey, tuned PAX, and `work_mem=1GB`. Hot is the minimum of runs two through five, and every stock/vector output matches exactly.

Q24, from `STRING-BENCHMARK.md`:

| Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | ---: | ---: | ---: |
| Postgres | 282.151 | 142.578 | **1.98x** |
| ORCA | 277.328 | 146.835 | **1.89x** |

Q28, from the refreshed `GROUPED-BENCHMARK.md`:

| Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | ---: | ---: | ---: |
| Postgres | 109.691 | 63.009 | **1.74x** |
| ORCA | 127.479 | 65.000 | **1.96x** |

## Full-suite and target results at the string optimization stage

| Query | Previous local (ms) | Current local (ms) | Previous projected (s) | Current projected (s) | 2x CH target (s) | Additional speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| q24 | 290.018 | 134.874 | 7.778 | 3.540 | 0.152 | **23.29x** |
| q28 | 120.187 | 53.086 | 3.585 | 1.494 | 0.096 | **15.56x** |

Q24 now uses `VecScan -> VecFilter -> VecTopK` with CTID late materialization. Its remaining multiplier dropped from **51.17x to 23.29x**. Reaching published DataFusion q24 time of 1.179s requires another **3.00x** from the current projection.

Q28 uses `VecScan -> VecFilter -> VecHashAgg`. Its remaining multiplier dropped from **37.34x to 15.56x**, and it now receives a projected speedup instead of being classified as parity.

Overall projection at that stage:

- Hot geometric-mean ratio: **18.03x -> 10.90x**.
- Combined ratio: **13.06x -> 8.71x**.
- Queries within 2x ClickHouse: **4/43**.

## Remaining q24 cost

Late materialization is still the main local overhead. `OrcReader::GetTuple` decodes a complete group for each required block. Block ordering reuses readers when winners share a block, but it cannot avoid decoding unrelated rows in each selected group. Further gains require a batched/projected reader path or a generalized n-gram substring index. Current PAX Bloom filters support equality/IN and cannot prune `%google%`.

Raw plans are in `q24-vector-explain.txt` and `q28-vector-explain.txt`. Timing samples are in `string-benchmark-timings.csv` and `grouped-benchmark-timings.csv`.

## Verification

- All four vector regressions pass, including exact wide-row substring top-k, UTF-8 length aggregates, length-based top-k with `NULLS LAST`, and complex-LIKE fallback.
- Randomized correctness: 120 PAX shapes plus Parquet comparisons pass.
- Full ClickBench: 172 successful outputs, 516 timing samples, and all 14 deterministic checks pass.
- Existing PAX suite: 31/34; only the known `cbdb_parallel`, `cluster`, and `db_size_functions` failures remain.
