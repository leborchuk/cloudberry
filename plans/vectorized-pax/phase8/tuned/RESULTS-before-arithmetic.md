# Current tuned ClickBench results and the 2x ClickHouse target

The current implementation uses the native vector executor with exact, memory-bounded distinct aggregation, focused PAX min/max statistics, Odyssey session pooling, and `work_mem=1GB` per operation per segment. Bloom filters and Velox are excluded. All 43 queries ran with both planners and vectorization off/on, with 516 timing samples per suite. Hot time is the minimum of runs two and three.

The local tuned time is the best current configuration per query on one million rows. The projection divides published full-dataset Cloudberry time by the measured direct-stock/tuned speedup only for queries with an active `VecAgg`/`VecTopK` or a proven min/max predicate. Stock shapes and Odyssey receive no separate estimated speedup. The needed time is `2 * published ClickHouse hot time` on c8g.metal-48xl. `Additional speedup` starts from the tuned projection, while the final speedup column starts from the original published Cloudberry result. This is a scenario, not a full-scale score.

Published sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json) and [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json).

| Query | Local tuned (ms) | Projected current (s) | Needed for 2x CH (s) | Additional speedup | Official CB speedup needed | Active path |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| q01 | 1.167 | 0.046 | 0.002 | 23.25x | 541.50x | Postgres/VecAgg |
| q02 | 3.781 | 0.042 | 0.018 | 2.31x | 12.83x | Postgres/VecAgg+minmax |
| q03 | 1.673 | 0.082 | 0.020 | 4.11x | 62.10x | Postgres/VecAgg |
| q04 | 1.757 | 0.061 | 0.020 | 3.07x | 41.25x | Postgres/VecAgg |
| q05 | 7.405 | 0.113 | 0.114 | 1.00x | 18.97x | Postgres/VecAgg |
| q06 | 42.864 | 2.741 | 0.142 | 19.30x | 19.30x | stock |
| q07 | 2.430 | 0.089 | 0.014 | 6.39x | 60.93x | Postgres/VecAgg |
| q08 | 14.206 | 0.237 | 0.028 | 8.46x | 8.46x | stock |
| q09 | 62.479 | 4.113 | 0.418 | 9.84x | 9.84x | stock |
| q10 | 92.002 | 4.724 | 0.430 | 10.99x | 10.99x | stock |
| q11 | 23.302 | 0.785 | 0.170 | 4.62x | 4.62x | stock |
| q12 | 36.769 | 0.787 | 0.152 | 5.18x | 5.18x | stock |
| q13 | 34.227 | 1.800 | 0.162 | 11.11x | 11.11x | stock |
| q14 | 43.007 | 2.766 | 0.212 | 13.05x | 13.05x | stock |
| q15 | 39.823 | 1.761 | 0.180 | 9.78x | 9.78x | stock |
| q16 | 50.424 | 2.808 | 0.122 | 23.02x | 23.02x | stock |
| q17 | 70.609 | 3.797 | 0.282 | 13.46x | 13.46x | stock |
| q18 | 50.640 | 1.845 | 0.228 | 8.09x | 8.09x | stock |
| q19 | 199.596 | 6.773 | 0.478 | 14.17x | 14.17x | stock |
| q20 | 9.276 | 0.128 | 0.004 | 32.07x | 62.50x | ORCA/minmax |
| q21 | 58.810 | 1.710 | 0.142 | 12.04x | 12.04x | stock |
| q22 | 64.909 | 1.815 | 0.050 | 36.30x | 36.30x | stock |
| q23 | 145.291 | 2.501 | 0.188 | 13.30x | 13.30x | stock |
| q24 | 306.029 | 7.778 | 0.152 | 51.17x | 51.17x | stock |
| q25 | 37.372 | 1.221 | 0.092 | 13.27x | 13.27x | stock |
| q26 | 33.649 | 0.817 | 0.074 | 11.04x | 11.04x | stock |
| q27 | 37.603 | 1.146 | 0.056 | 20.46x | 20.46x | stock |
| q28 | 135.413 | 3.585 | 0.096 | 37.34x | 37.34x | stock |
| q29 | 1991.111 | 28.002 | 1.486 | 18.84x | 18.84x | stock |
| q30 | 223.261 | 7.032 | 0.138 | 50.96x | 50.96x | stock |
| q31 | 38.160 | 1.138 | 0.130 | 8.75x | 8.75x | stock |
| q32 | 53.021 | 1.756 | 0.182 | 9.65x | 9.65x | stock |
| q33 | 447.555 | 7.926 | 0.728 | 10.89x | 10.89x | stock |
| q34 | 168.227 | 7.572 | 0.610 | 12.41x | 12.41x | stock |
| q35 | 207.522 | 8.012 | 0.742 | 10.80x | 10.80x | stock |
| q36 | 78.143 | 3.690 | 0.098 | 37.65x | 37.65x | stock |
| q37 | 100.301 | 0.047 | 0.096 | 1.00x | 1.00x | Postgres/minmax |
| q38 | 39.849 | 0.030 | 0.058 | 1.00x | 1.00x | Postgres/minmax |
| q39 | 24.571 | 0.054 | 0.048 | 1.12x | 2.29x | Postgres/minmax |
| q40 | 156.451 | 0.084 | 0.208 | 1.00x | 1.00x | Postgres/minmax |
| q41 | 23.032 | 0.027 | 0.032 | 1.00x | 1.59x | ORCA/minmax |
| q42 | 19.581 | 0.028 | 0.024 | 1.16x | 2.29x | Postgres/minmax |
| q43 | 38.433 | 0.044 | 0.022 | 2.01x | 2.82x | Postgres/minmax |

## Aggregate results

| Planner | Vector | Direct stock total (ms) | Tuned total (ms) | Tuned/direct |
| --- | --- | ---: | ---: | ---: |
| Postgres | off | 5864.144 | 5584.894 | 0.952x |
| Postgres | on | 5812.695 | 5418.426 | 0.932x |
| ORCA | off | 6061.866 | 5865.141 | 0.968x |
| ORCA | on | 5822.284 | 5769.279 | 0.991x |

- Queries projected within 2x ClickHouse: **5/43**.
- Hot geometric-mean ratio: **18.03x -> 11.77x**.
- Combined ratio: **13.06x -> 9.26x**.
- Load-time ratio remains **2.33x** and data-size ratio **2.38x**; full-scale PAX load and size were not remeasured.
- Direct and tuned suites each produced 172 successful outputs and 516 timing samples. Every non-tied stock/vector output matches exactly, and all 14 deterministic tie-breaker checks pass per suite.

## Closest remaining queries

These queries need the smallest additional multipliers to reach 2x ClickHouse:

- q39: **1.12x** additional speedup; projected 0.054s versus needed 0.048s.
- q42: **1.16x** additional speedup; projected 0.028s versus needed 0.024s.
- q43: **2.01x** additional speedup; projected 0.044s versus needed 0.022s.
- q02: **2.31x** additional speedup; projected 0.042s versus needed 0.018s.
- q04: **3.07x** additional speedup; projected 0.061s versus needed 0.020s.
- q03: **4.11x** additional speedup; projected 0.082s versus needed 0.020s.
- q11: **4.62x** additional speedup; projected 0.785s versus needed 0.170s.
- q12: **5.18x** additional speedup; projected 0.787s versus needed 0.152s.
- q07: **6.39x** additional speedup; projected 0.089s versus needed 0.014s.
- q18: **8.09x** additional speedup; projected 1.845s versus needed 0.228s.

`per-query.csv` also contains direct-stock time, published Cloudberry/ClickHouse times, combined measured speedup, remaining seconds, and the active planner/path. `direct/` and `highmem/` contain raw timings, plans, outputs, and correctness checks.
