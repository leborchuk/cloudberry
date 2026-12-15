# Current tuned ClickBench results and the 2x ClickHouse target

The current implementation uses the native vector executor with exact, memory-bounded distinct aggregation, overflow-checked vector arithmetic, focused PAX min/max statistics, Odyssey session pooling, and `work_mem=1GB` per operation per segment. Bloom filters and Velox are excluded. All 43 queries ran with both planners and vectorization off/on, with 516 timing samples per suite. Hot time is the minimum of runs two and three.

The local tuned time is the best current configuration per query on one million rows. The projection divides published full-dataset Cloudberry time by the measured direct-stock/tuned speedup only for queries with an active `VecAgg`/`VecTopK` or a proven min/max predicate. Stock shapes and Odyssey receive no separate estimated speedup. The needed time is `2 * published ClickHouse hot time` on c8g.metal-48xl. `Additional speedup` starts from the tuned projection, while the final speedup column starts from the original published Cloudberry result. This is a scenario, not a full-scale score.

Published sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json) and [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json).

| Query | Local tuned (ms) | Projected current (s) | Needed for 2x CH (s) | Additional speedup | Official CB speedup needed | Active path |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| q01 | 1.105 | 0.044 | 0.002 | 22.01x | 541.50x | Postgres/VecAgg |
| q02 | 3.808 | 0.042 | 0.018 | 2.33x | 12.83x | Postgres/VecAgg+minmax |
| q03 | 1.590 | 0.078 | 0.020 | 3.91x | 62.10x | Postgres/VecAgg |
| q04 | 1.731 | 0.060 | 0.020 | 3.02x | 41.25x | Postgres/VecAgg |
| q05 | 7.264 | 0.111 | 0.114 | 1.00x | 18.97x | Postgres/VecAgg |
| q06 | 53.017 | 2.741 | 0.142 | 19.30x | 19.30x | stock |
| q07 | 3.816 | 0.140 | 0.014 | 10.03x | 60.93x | Postgres/VecAgg |
| q08 | 14.207 | 0.237 | 0.028 | 8.46x | 8.46x | stock |
| q09 | 53.049 | 4.113 | 0.418 | 9.84x | 9.84x | stock |
| q10 | 89.198 | 4.724 | 0.430 | 10.99x | 10.99x | stock |
| q11 | 28.143 | 0.785 | 0.170 | 4.62x | 4.62x | stock |
| q12 | 37.466 | 0.787 | 0.152 | 5.18x | 5.18x | stock |
| q13 | 31.763 | 1.800 | 0.162 | 11.11x | 11.11x | stock |
| q14 | 42.041 | 2.766 | 0.212 | 13.05x | 13.05x | stock |
| q15 | 42.418 | 1.761 | 0.180 | 9.78x | 9.78x | stock |
| q16 | 50.288 | 2.808 | 0.122 | 23.02x | 23.02x | stock |
| q17 | 79.184 | 3.797 | 0.282 | 13.46x | 13.46x | stock |
| q18 | 66.025 | 1.845 | 0.228 | 8.09x | 8.09x | stock |
| q19 | 167.311 | 6.773 | 0.478 | 14.17x | 14.17x | stock |
| q20 | 8.444 | 0.117 | 0.004 | 29.19x | 62.50x | Postgres/minmax |
| q21 | 59.848 | 1.710 | 0.142 | 12.04x | 12.04x | stock |
| q22 | 58.559 | 1.815 | 0.050 | 36.30x | 36.30x | stock |
| q23 | 125.019 | 2.501 | 0.188 | 13.30x | 13.30x | stock |
| q24 | 274.360 | 7.778 | 0.152 | 51.17x | 51.17x | stock |
| q25 | 26.027 | 1.221 | 0.092 | 13.27x | 13.27x | stock |
| q26 | 22.957 | 0.817 | 0.074 | 11.04x | 11.04x | stock |
| q27 | 26.115 | 1.146 | 0.056 | 20.46x | 20.46x | stock |
| q28 | 126.653 | 3.585 | 0.096 | 37.34x | 37.34x | stock |
| q29 | 1251.580 | 28.002 | 1.486 | 18.84x | 18.84x | stock |
| q30 | 62.472 | 1.819 | 0.138 | 13.18x | 50.96x | Postgres/VecAgg |
| q31 | 42.761 | 1.138 | 0.130 | 8.75x | 8.75x | stock |
| q32 | 54.415 | 1.756 | 0.182 | 9.65x | 9.65x | stock |
| q33 | 477.260 | 7.926 | 0.728 | 10.89x | 10.89x | stock |
| q34 | 217.471 | 7.572 | 0.610 | 12.41x | 12.41x | stock |
| q35 | 204.022 | 8.012 | 0.742 | 10.80x | 10.80x | stock |
| q36 | 70.860 | 3.690 | 0.098 | 37.65x | 37.65x | stock |
| q37 | 95.823 | 0.045 | 0.096 | 1.00x | 1.00x | ORCA/minmax |
| q38 | 31.988 | 0.024 | 0.058 | 1.00x | 1.00x | Postgres/minmax |
| q39 | 22.574 | 0.050 | 0.048 | 1.03x | 2.29x | Postgres/minmax |
| q40 | 139.989 | 0.075 | 0.208 | 1.00x | 1.00x | Postgres/minmax |
| q41 | 20.361 | 0.024 | 0.032 | 1.00x | 1.59x | Postgres/minmax |
| q42 | 18.834 | 0.027 | 0.024 | 1.12x | 2.29x | Postgres/minmax |
| q43 | 34.234 | 0.039 | 0.022 | 1.79x | 2.82x | Postgres/minmax |

## Aggregate results

| Planner | Vector | Direct stock total (ms) | Tuned total (ms) | Tuned/direct |
| --- | --- | ---: | ---: | ---: |
| Postgres | off | 5864.144 | 4878.976 | 0.832x |
| Postgres | on | 5812.695 | 4593.190 | 0.790x |
| ORCA | off | 6061.866 | 5136.609 | 0.847x |
| ORCA | on | 5822.284 | 4655.550 | 0.800x |

- Queries projected within 2x ClickHouse: **5/43**.
- Hot geometric-mean ratio: **18.03x -> 11.31x**.
- Combined ratio: **13.06x -> 8.97x**.
- Load-time ratio remains **2.33x** and data-size ratio **2.38x**; full-scale PAX load and size were not remeasured.
- Direct and tuned suites each produced 172 successful outputs and 516 timing samples. Every non-tied stock/vector output matches exactly, and all 14 deterministic tie-breaker checks pass per suite.

## Closest remaining queries

These queries need the smallest additional multipliers to reach 2x ClickHouse:

- q39: **1.03x** additional speedup; projected 0.050s versus needed 0.048s.
- q42: **1.12x** additional speedup; projected 0.027s versus needed 0.024s.
- q43: **1.79x** additional speedup; projected 0.039s versus needed 0.022s.
- q02: **2.33x** additional speedup; projected 0.042s versus needed 0.018s.
- q04: **3.02x** additional speedup; projected 0.060s versus needed 0.020s.
- q03: **3.91x** additional speedup; projected 0.078s versus needed 0.020s.
- q11: **4.62x** additional speedup; projected 0.785s versus needed 0.170s.
- q12: **5.18x** additional speedup; projected 0.787s versus needed 0.152s.
- q18: **8.09x** additional speedup; projected 1.845s versus needed 0.228s.
- q08: **8.46x** additional speedup; projected 0.237s versus needed 0.028s.

`per-query.csv` also contains direct-stock time, published Cloudberry/ClickHouse times, combined measured speedup, remaining seconds, and the active planner/path. `direct/` and `arithmetic/` contain raw timings, plans, outputs, and correctness checks.
