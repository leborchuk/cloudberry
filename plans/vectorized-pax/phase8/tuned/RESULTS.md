# Current tuned ClickBench results and the 2x ClickHouse target

The current implementation uses the native vector executor with exact, memory-bounded distinct and grouped partial aggregation, overflow-checked vector arithmetic, zero-copy string filtering and UTF-8 length evaluation, focused PAX min/max statistics, Odyssey session pooling, and `work_mem=1GB` per operation per segment. Bloom filters and Velox are excluded. All 43 queries ran with both planners and vectorization off/on, with 516 timing samples per suite. Hot time is the minimum of runs two and three.

The local tuned time is the best current configuration per query on one million rows. The projection divides published full-dataset Cloudberry time by the measured direct-stock/tuned speedup only for queries with an active vector operator and at least a 10% paired same-run gain, or a proven min/max predicate. Vector parity and stock shapes receive no estimated speedup, and Odyssey receives no separate estimated speedup. The needed time is `2 * published ClickHouse hot time` on c8g.metal-48xl. `Additional speedup` starts from the tuned projection, while the final speedup column starts from the original published Cloudberry result. This is a scenario, not a full-scale score.

Published sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json) and [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json).

The table is sorted by the additional speedup still required, largest first. Measured improvement is the direct-stock/local-vector speedup used by the projection; parity paths receive 1.00x.

| Query | Implemented path | Direct stock (ms) | Local tuned (ms) | Measured improvement | Projected current (s) | Needed for 2x CH (s) | Additional speedup | Official CB speedup needed |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| q01 | Postgres/VecAgg | 27.184 | 1.867 | 14.56x | 0.074 | 0.002 | 37.19x | 541.50x |
| q24 | Postgres/VecTopK | 296.312 | 148.599 | 1.99x | 3.901 | 0.152 | 25.66x | 51.17x |
| q36 | Postgres/VecHashAgg | 76.905 | 50.491 | 1.52x | 2.423 | 0.098 | 24.72x | 37.65x |
| q22 | ORCA/VecHashAgg | 72.226 | 39.894 | 1.81x | 1.003 | 0.050 | 20.05x | 36.30x |
| q06 | stock | 56.213 | 20.652 | 1.00x | 2.741 | 0.142 | 19.30x | 19.30x |
| q28 | Postgres/VecHashAgg | 127.378 | 63.786 | 2.00x | 1.795 | 0.096 | 18.70x | 37.34x |
| q20 | ORCA/VecFilter+minmax | 18.079 | 5.101 | 3.54x | 0.071 | 0.004 | 17.63x | 62.50x |
| q30 | Postgres/VecAgg | 241.495 | 71.860 | 3.36x | 2.092 | 0.138 | 15.16x | 50.96x |
| q34 | VecHashAgg parity | 223.737 | 228.297 | 1.00x | 7.572 | 0.610 | 12.41x | 12.41x |
| q29 | Postgres/VecHashAgg | 1957.445 | 1220.619 | 1.60x | 17.461 | 1.486 | 11.75x | 18.84x |
| q19 | ORCA/VecHashAgg | 207.516 | 161.351 | 1.29x | 5.266 | 0.478 | 11.02x | 14.17x |
| q33 | stock | 342.127 | 396.927 | 1.00x | 7.926 | 0.728 | 10.89x | 10.89x |
| q35 | VecHashAgg parity | 207.230 | 224.391 | 1.00x | 8.012 | 0.742 | 10.80x | 10.80x |
| q09 | stock | 60.402 | 26.829 | 1.00x | 4.113 | 0.418 | 9.84x | 9.84x |
| q23 | ORCA/VecHashAgg | 130.588 | 89.659 | 1.46x | 1.717 | 0.188 | 9.13x | 13.30x |
| q16 | ORCA/VecHashAgg | 51.471 | 17.411 | 2.96x | 0.950 | 0.122 | 7.79x | 23.02x |
| q17 | Postgres/VecHashAgg | 74.126 | 41.436 | 1.79x | 2.123 | 0.282 | 7.53x | 13.46x |
| q14 | ORCA/VecFilter | 43.725 | 22.737 | 1.92x | 1.438 | 0.212 | 6.78x | 13.05x |
| q07 | Postgres/VecAgg | 23.185 | 2.563 | 9.05x | 0.094 | 0.014 | 6.74x | 60.93x |
| q10 | ORCA/VecHashAgg | 92.531 | 55.396 | 1.67x | 2.828 | 0.430 | 6.58x | 10.99x |
| q32 | ORCA/VecFilter | 47.006 | 30.977 | 1.52x | 1.157 | 0.182 | 6.36x | 9.65x |
| q15 | ORCA/VecFilter | 39.729 | 25.781 | 1.54x | 1.143 | 0.180 | 6.35x | 9.78x |
| q18 | Postgres/VecHashAgg | 55.239 | 38.169 | 1.45x | 1.275 | 0.228 | 5.59x | 8.09x |
| q03 | Postgres/VecAgg | 25.251 | 2.164 | 11.67x | 0.106 | 0.020 | 5.32x | 62.10x |
| q21 | Postgres/VecAgg | 68.868 | 29.627 | 2.32x | 0.736 | 0.142 | 5.18x | 12.04x |
| q13 | ORCA/VecHashAgg | 44.729 | 19.534 | 2.29x | 0.786 | 0.162 | 4.85x | 11.11x |
| q31 | ORCA/VecFilter | 44.289 | 23.441 | 1.89x | 0.602 | 0.130 | 4.63x | 8.75x |
| q08 | Postgres/VecHashAgg | 16.031 | 8.207 | 1.95x | 0.121 | 0.028 | 4.33x | 8.46x |
| q04 | Postgres/VecAgg | 23.607 | 2.102 | 11.23x | 0.073 | 0.020 | 3.67x | 41.25x |
| q02 | Postgres/VecAgg+minmax | 20.976 | 3.802 | 5.52x | 0.042 | 0.018 | 2.33x | 12.83x |
| q43 | ORCA/VecFilter+minmax | 53.886 | 40.995 | 1.31x | 0.047 | 0.022 | 2.14x | 2.82x |
| q12 | Postgres/VecFilter | 30.305 | 9.381 | 3.23x | 0.244 | 0.152 | 1.60x | 5.18x |
| q11 | Postgres/VecFilter | 31.246 | 8.965 | 3.49x | 0.225 | 0.170 | 1.32x | 4.62x |
| q39 | Postgres/VecFilter+minmax | 50.067 | 27.835 | 1.80x | 0.061 | 0.048 | 1.27x | 2.29x |
| q05 | Postgres/VecAgg | 141.971 | 7.834 | 18.12x | 0.119 | 0.114 | 1.05x | 18.97x |
| q25 | Postgres/IndexOnly | 25.743 | 0.788 | 32.67x | 0.037 | 0.092 | 1.00x | 13.27x |
| q26 | Postgres/IndexOnly | 24.457 | 0.775 | 31.56x | 0.026 | 0.074 | 1.00x | 11.04x |
| q27 | Postgres/IndexOnly | 25.697 | 0.677 | 37.96x | 0.030 | 0.056 | 1.00x | 20.46x |
| q37 | Postgres/VecHashAgg+minmax | 171.344 | 129.605 | 1.32x | 0.061 | 0.096 | 1.00x | 1.00x |
| q38 | Postgres/VecHashAgg+minmax | 75.142 | 39.621 | 1.90x | 0.030 | 0.058 | 1.00x | 1.00x |
| q40 | ORCA/VecFilter+minmax | 196.030 | 186.991 | 1.05x | 0.100 | 0.208 | 1.00x | 1.00x |
| q41 | Postgres/VecFilter+minmax | 43.172 | 21.862 | 1.97x | 0.026 | 0.032 | 1.00x | 1.59x |
| q42 | Postgres/VecFilter+minmax | 38.580 | 15.557 | 2.48x | 0.022 | 0.024 | 1.00x | 2.29x |

## Implemented optimizations

- **Ungrouped vector aggregation:** count, sum, average, min/max, filters, and computed inputs emit stock partial states.
- **Exact distinct aggregation:** memory-bounded hash deduplication with sorted-run spilling and merge; q05 is the main ClickBench example.
- **Grouped and simple aggregation:** existing partial HashAgg nodes are replaced by VecHashAgg with recursive spilling and streamed final-group output. Non-distinct simple count, sum, and average emit stock final states through catalog finalizers. Selective VecFilter also accelerates stock aggregates without adding stages. Q08, q13, q16, q28, q31, q32, and q36 show measured wins.
- **Universal scans and additional aggregate shapes:** supported direct scans use VecScan without profitability gates. Single-stage and streaming partial HashAgg use the same replacement, mixed grouped distinct retains deduplication keys, and `extract(minute ...)` works as a numeric grouping key. Q10, q17, q18, and q19 show measured gains; q33 and q40 use vector scan/filter below their existing Motion and stock final aggregate.
- **String filtering, length, and text aggregates:** zero-copy Arrow string views accelerate comparisons and substring LIKE; allocation-free UTF-8 length uses an ASCII fast path and direct aggregate updates. Text min/max preserves collation semantics. Q24 uses fused VecTopK, while q21-q23 use VecAgg/VecHashAgg or selective VecFilter beneath stock aggregates.
- **Overflow-checked arithmetic:** integer column/constant addition, subtraction, and multiplication are fused into VecAgg; q30 is the main example.
- **PAX min/max statistics and sparse filters:** selective queries avoid reading groups when the predicate cannot match.
- **PAX index-only scans:** ordered covering and partial B-tree indexes replace SeqScan and TopK for q25-q27. Snapshot-aware visibility checks avoid decoding table rows; measured execution reports zero heap fetches.
- **Test runtime:** Odyssey session pooling and `work_mem=1GB` are used consistently. Odyssey receives no separate projected speedup.

## Aggregate results

| Planner | Vector | Direct stock total (ms) | Tuned total (ms) | Tuned/direct |
| --- | --- | ---: | ---: | ---: |
| Postgres | off | 5864.144 | 6618.944 | 1.129x |
| Postgres | on | 5812.695 | 5295.223 | 0.911x |
| ORCA | off | 6061.866 | 5825.312 | 0.961x |
| ORCA | on | 5822.284 | 4570.926 | 0.785x |

- Queries projected within 2x ClickHouse: **8/43**.
- Hot geometric-mean ratio: **18.03x -> 6.88x**.
- Combined ratio: **13.06x -> 6.02x**.
- Load-time ratio remains **2.33x** and data-size ratio **2.38x**; full-scale PAX load and size were not remeasured.
- Direct and tuned suites each produced 172 successful outputs and 516 timing samples. Every non-tied stock/vector output matches exactly, and all 16 deterministic tie-breaker checks pass per suite.

## Closest remaining queries

These queries need the smallest additional multipliers to reach 2x ClickHouse:

- q05: **1.05x** additional speedup; projected 0.119s versus needed 0.114s.
- q39: **1.27x** additional speedup; projected 0.061s versus needed 0.048s.
- q11: **1.32x** additional speedup; projected 0.225s versus needed 0.170s.
- q12: **1.60x** additional speedup; projected 0.244s versus needed 0.152s.
- q43: **2.14x** additional speedup; projected 0.047s versus needed 0.022s.
- q02: **2.33x** additional speedup; projected 0.042s versus needed 0.018s.
- q04: **3.67x** additional speedup; projected 0.073s versus needed 0.020s.
- q08: **4.33x** additional speedup; projected 0.121s versus needed 0.028s.
- q31: **4.63x** additional speedup; projected 0.602s versus needed 0.130s.
- q13: **4.85x** additional speedup; projected 0.786s versus needed 0.162s.

`per-query.csv` also contains direct-stock time, published Cloudberry/ClickHouse times, combined measured speedup, remaining seconds, and the active planner/path. `direct/` and `grouped/` contain raw timings, plans, outputs, and correctness checks. Focused five-run benchmarks are in `GROUPED-BENCHMARK.md`, `STRING-BENCHMARK.md`, `TEXT-AGGREGATE-BENCHMARK.md`, and `SIMPLE-COUNT-BENCHMARK.md`.
