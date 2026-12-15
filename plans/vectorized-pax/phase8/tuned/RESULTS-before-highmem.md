# Current tuned ClickBench results and the 2x ClickHouse target

The current implementation uses the native vector executor with exact, memory-bounded distinct aggregation, focused PAX min/max statistics, and Odyssey session pooling. Bloom filters and Velox are excluded. All 43 queries ran with both planners and vectorization off/on, with 516 timing samples per suite. Hot time is the minimum of runs two and three.

The local tuned time is the best current configuration per query on one million rows. The projection divides published full-dataset Cloudberry time by the measured direct-stock/tuned speedup only for queries with an active `VecAgg`/`VecTopK` or a proven min/max predicate. Stock shapes and Odyssey receive no separate estimated speedup. The needed time is `2 * published ClickHouse hot time` on c8g.metal-48xl. `Additional speedup` starts from the tuned projection, while the final speedup column starts from the original published Cloudberry result. This is a scenario, not a full-scale score.

Published sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json) and [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json).

| Query | Local tuned (ms) | Projected current (s) | Needed for 2x CH (s) | Additional speedup | Official CB speedup needed | Active path |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| q01 | 1.301 | 0.052 | 0.002 | 25.92x | 541.50x | Postgres/VecAgg |
| q02 | 3.707 | 0.041 | 0.018 | 2.27x | 12.83x | Postgres/VecAgg+minmax |
| q03 | 1.798 | 0.088 | 0.020 | 4.42x | 62.10x | Postgres/VecAgg |
| q04 | 1.897 | 0.066 | 0.020 | 3.31x | 41.25x | Postgres/VecAgg |
| q05 | 7.602 | 0.116 | 0.114 | 1.02x | 18.97x | Postgres/VecAgg |
| q06 | 59.248 | 2.741 | 0.142 | 19.30x | 19.30x | stock |
| q07 | 2.343 | 0.086 | 0.014 | 6.16x | 60.93x | Postgres/VecAgg |
| q08 | 16.958 | 0.237 | 0.028 | 8.46x | 8.46x | stock |
| q09 | 64.563 | 4.113 | 0.418 | 9.84x | 9.84x | stock |
| q10 | 85.505 | 4.724 | 0.430 | 10.99x | 10.99x | stock |
| q11 | 24.695 | 0.785 | 0.170 | 4.62x | 4.62x | stock |
| q12 | 32.069 | 0.787 | 0.152 | 5.18x | 5.18x | stock |
| q13 | 37.315 | 1.800 | 0.162 | 11.11x | 11.11x | stock |
| q14 | 42.340 | 2.766 | 0.212 | 13.05x | 13.05x | stock |
| q15 | 39.951 | 1.761 | 0.180 | 9.78x | 9.78x | stock |
| q16 | 51.214 | 2.808 | 0.122 | 23.02x | 23.02x | stock |
| q17 | 83.251 | 3.797 | 0.282 | 13.46x | 13.46x | stock |
| q18 | 56.257 | 1.845 | 0.228 | 8.09x | 8.09x | stock |
| q19 | 179.391 | 6.773 | 0.478 | 14.17x | 14.17x | stock |
| q20 | 9.576 | 0.132 | 0.004 | 33.10x | 62.50x | ORCA/minmax |
| q21 | 57.025 | 1.710 | 0.142 | 12.04x | 12.04x | stock |
| q22 | 62.889 | 1.815 | 0.050 | 36.30x | 36.30x | stock |
| q23 | 118.489 | 2.501 | 0.188 | 13.30x | 13.30x | stock |
| q24 | 273.465 | 7.778 | 0.152 | 51.17x | 51.17x | stock |
| q25 | 37.460 | 1.221 | 0.092 | 13.27x | 13.27x | stock |
| q26 | 29.746 | 0.817 | 0.074 | 11.04x | 11.04x | stock |
| q27 | 37.500 | 1.146 | 0.056 | 20.46x | 20.46x | stock |
| q28 | 126.110 | 3.585 | 0.096 | 37.34x | 37.34x | stock |
| q29 | 1316.235 | 28.002 | 1.486 | 18.84x | 18.84x | stock |
| q30 | 213.358 | 7.032 | 0.138 | 50.96x | 50.96x | stock |
| q31 | 44.520 | 1.138 | 0.130 | 8.75x | 8.75x | stock |
| q32 | 53.405 | 1.756 | 0.182 | 9.65x | 9.65x | stock |
| q33 | 419.699 | 7.926 | 0.728 | 10.89x | 10.89x | stock |
| q34 | 205.787 | 7.572 | 0.610 | 12.41x | 12.41x | stock |
| q35 | 207.412 | 8.012 | 0.742 | 10.80x | 10.80x | stock |
| q36 | 70.114 | 3.690 | 0.098 | 37.65x | 37.65x | stock |
| q37 | 90.614 | 0.043 | 0.096 | 1.00x | 1.00x | Postgres/minmax |
| q38 | 33.072 | 0.025 | 0.058 | 1.00x | 1.00x | Postgres/minmax |
| q39 | 22.806 | 0.050 | 0.048 | 1.04x | 2.29x | Postgres/minmax |
| q40 | 142.894 | 0.077 | 0.208 | 1.00x | 1.00x | Postgres/minmax |
| q41 | 20.258 | 0.024 | 0.032 | 1.00x | 1.59x | Postgres/minmax |
| q42 | 18.698 | 0.027 | 0.024 | 1.11x | 2.29x | Postgres/minmax |
| q43 | 38.436 | 0.044 | 0.022 | 2.01x | 2.82x | ORCA/minmax |

## Aggregate results

| Planner | Vector | Direct stock total (ms) | Tuned total (ms) | Tuned/direct |
| --- | --- | ---: | ---: | ---: |
| Postgres | off | 5864.144 | 5000.469 | 0.853x |
| Postgres | on | 5812.695 | 4725.515 | 0.813x |
| ORCA | off | 6061.866 | 5085.427 | 0.839x |
| ORCA | on | 5822.284 | 4807.985 | 0.826x |

- Queries projected within 2x ClickHouse: **4/43**.
- Hot geometric-mean ratio: **18.03x -> 11.70x**.
- Combined ratio: **13.06x -> 9.21x**.
- Load-time ratio remains **2.33x** and data-size ratio **2.38x**; full-scale PAX load and size were not remeasured.
- Direct and tuned suites each produced 172 successful outputs and 516 timing samples. Every non-tied stock/vector output matches exactly, and all 14 deterministic tie-breaker checks pass per suite.

## Closest remaining queries

These queries need the smallest additional multipliers to reach 2x ClickHouse:

- q05: **1.02x** additional speedup; projected 0.116s versus needed 0.114s.
- q39: **1.04x** additional speedup; projected 0.050s versus needed 0.048s.
- q42: **1.11x** additional speedup; projected 0.027s versus needed 0.024s.
- q43: **2.01x** additional speedup; projected 0.044s versus needed 0.022s.
- q02: **2.27x** additional speedup; projected 0.041s versus needed 0.018s.
- q04: **3.31x** additional speedup; projected 0.066s versus needed 0.020s.
- q03: **4.42x** additional speedup; projected 0.088s versus needed 0.020s.
- q11: **4.62x** additional speedup; projected 0.785s versus needed 0.170s.
- q12: **5.18x** additional speedup; projected 0.787s versus needed 0.152s.
- q07: **6.16x** additional speedup; projected 0.086s versus needed 0.014s.

`per-query.csv` also contains direct-stock time, published Cloudberry/ClickHouse times, combined measured speedup, remaining seconds, and the active planner/path. `direct/` and `distinct/` contain raw timings, plans, outputs, and correctness checks.
