# Current tuned ClickBench results and the 2x ClickHouse target

The current implementation uses the native vector executor with exact, memory-bounded distinct and grouped partial aggregation, overflow-checked vector arithmetic, focused PAX min/max statistics, Odyssey session pooling, and `work_mem=1GB` per operation per segment. Bloom filters and Velox are excluded. All 43 queries ran with both planners and vectorization off/on, with 516 timing samples per suite. Hot time is the minimum of runs two and three.

The local tuned time is the best current configuration per query on one million rows. The projection divides published full-dataset Cloudberry time by the measured direct-stock/tuned speedup only for queries with an active vector operator and at least a 10% paired same-run gain, or a proven min/max predicate. Vector parity and stock shapes receive no estimated speedup, and Odyssey receives no separate estimated speedup. The needed time is `2 * published ClickHouse hot time` on c8g.metal-48xl. `Additional speedup` starts from the tuned projection, while the final speedup column starts from the original published Cloudberry result. This is a scenario, not a full-scale score.

Published sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json) and [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json).

| Query | Local tuned (ms) | Projected current (s) | Needed for 2x CH (s) | Additional speedup | Official CB speedup needed | Active path |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| q01 | 1.100 | 0.044 | 0.002 | 21.91x | 541.50x | Postgres/VecAgg |
| q02 | 4.007 | 0.044 | 0.018 | 2.45x | 12.83x | Postgres/VecAgg+minmax |
| q03 | 1.760 | 0.087 | 0.020 | 4.33x | 62.10x | Postgres/VecAgg |
| q04 | 1.901 | 0.066 | 0.020 | 3.32x | 41.25x | Postgres/VecAgg |
| q05 | 8.095 | 0.123 | 0.114 | 1.08x | 18.97x | Postgres/VecAgg |
| q06 | 56.582 | 2.741 | 0.142 | 19.30x | 19.30x | stock |
| q07 | 2.595 | 0.095 | 0.014 | 6.82x | 60.93x | Postgres/VecAgg |
| q08 | 5.493 | 0.081 | 0.028 | 2.90x | 8.46x | Postgres/VecHashAgg |
| q09 | 58.788 | 4.113 | 0.418 | 9.84x | 9.84x | stock |
| q10 | 66.994 | 4.724 | 0.430 | 10.99x | 10.99x | stock |
| q11 | 26.215 | 0.785 | 0.170 | 4.62x | 4.62x | stock |
| q12 | 27.748 | 0.787 | 0.152 | 5.18x | 5.18x | stock |
| q13 | 23.074 | 0.929 | 0.162 | 5.73x | 11.11x | ORCA/VecHashAgg |
| q14 | 44.532 | 2.766 | 0.212 | 13.05x | 13.05x | stock |
| q15 | 33.983 | 1.761 | 0.180 | 9.78x | 9.78x | stock |
| q16 | 30.884 | 2.808 | 0.122 | 23.02x | 23.02x | stock |
| q17 | 69.535 | 3.797 | 0.282 | 13.46x | 13.46x | stock |
| q18 | 51.573 | 1.845 | 0.228 | 8.09x | 8.09x | stock |
| q19 | 128.871 | 6.773 | 0.478 | 14.17x | 14.17x | stock |
| q20 | 8.850 | 0.122 | 0.004 | 30.59x | 62.50x | Postgres/minmax |
| q21 | 57.489 | 1.710 | 0.142 | 12.04x | 12.04x | stock |
| q22 | 67.851 | 1.815 | 0.050 | 36.30x | 36.30x | stock |
| q23 | 111.411 | 2.501 | 0.188 | 13.30x | 13.30x | stock |
| q24 | 290.018 | 7.778 | 0.152 | 51.17x | 51.17x | stock |
| q25 | 37.629 | 1.221 | 0.092 | 13.27x | 13.27x | stock |
| q26 | 35.007 | 0.817 | 0.074 | 11.04x | 11.04x | stock |
| q27 | 38.139 | 1.146 | 0.056 | 20.46x | 20.46x | stock |
| q28 | 120.187 | 3.585 | 0.096 | 37.34x | 37.34x | VecHashAgg parity |
| q29 | 1996.696 | 28.002 | 1.486 | 18.84x | 18.84x | stock |
| q30 | 72.234 | 2.103 | 0.138 | 15.24x | 50.96x | Postgres/VecAgg |
| q31 | 45.340 | 1.138 | 0.130 | 8.75x | 8.75x | stock |
| q32 | 54.375 | 1.756 | 0.182 | 9.65x | 9.65x | stock |
| q33 | 452.527 | 7.926 | 0.728 | 10.89x | 10.89x | stock |
| q34 | 234.808 | 7.572 | 0.610 | 12.41x | 12.41x | stock |
| q35 | 160.610 | 8.012 | 0.742 | 10.80x | 10.80x | stock |
| q36 | 51.587 | 2.475 | 0.098 | 25.26x | 37.65x | Postgres/VecHashAgg |
| q37 | 88.431 | 0.042 | 0.096 | 1.00x | 1.00x | Postgres/minmax |
| q38 | 35.111 | 0.026 | 0.058 | 1.00x | 1.00x | Postgres/minmax |
| q39 | 23.299 | 0.051 | 0.048 | 1.07x | 2.29x | Postgres/minmax |
| q40 | 133.239 | 0.071 | 0.208 | 1.00x | 1.00x | Postgres/minmax |
| q41 | 22.501 | 0.027 | 0.032 | 1.00x | 1.59x | Postgres/minmax |
| q42 | 19.039 | 0.027 | 0.024 | 1.13x | 2.29x | Postgres/minmax |
| q43 | 35.810 | 0.041 | 0.022 | 1.87x | 2.82x | Postgres/minmax |

## Aggregate results

| Planner | Vector | Direct stock total (ms) | Tuned total (ms) | Tuned/direct |
| --- | --- | ---: | ---: | ---: |
| Postgres | off | 5864.144 | 5573.327 | 0.950x |
| Postgres | on | 5812.695 | 5156.558 | 0.887x |
| ORCA | off | 6061.866 | 5919.677 | 0.977x |
| ORCA | on | 5822.284 | 5265.704 | 0.904x |

- Queries projected within 2x ClickHouse: **4/43**.
- Hot geometric-mean ratio: **18.03x -> 10.84x**.
- Combined ratio: **13.06x -> 8.67x**.
- Load-time ratio remains **2.33x** and data-size ratio **2.38x**; full-scale PAX load and size were not remeasured.
- Direct and tuned suites each produced 172 successful outputs and 516 timing samples. Every non-tied stock/vector output matches exactly, and all 14 deterministic tie-breaker checks pass per suite.

## Closest remaining queries

These queries need the smallest additional multipliers to reach 2x ClickHouse:

- q39: **1.07x** additional speedup; projected 0.051s versus needed 0.048s.
- q05: **1.08x** additional speedup; projected 0.123s versus needed 0.114s.
- q42: **1.13x** additional speedup; projected 0.027s versus needed 0.024s.
- q43: **1.87x** additional speedup; projected 0.041s versus needed 0.022s.
- q02: **2.45x** additional speedup; projected 0.044s versus needed 0.018s.
- q08: **2.90x** additional speedup; projected 0.081s versus needed 0.028s.
- q04: **3.32x** additional speedup; projected 0.066s versus needed 0.020s.
- q03: **4.33x** additional speedup; projected 0.087s versus needed 0.020s.
- q11: **4.62x** additional speedup; projected 0.785s versus needed 0.170s.
- q12: **5.18x** additional speedup; projected 0.787s versus needed 0.152s.

`per-query.csv` also contains direct-stock time, published Cloudberry/ClickHouse times, combined measured speedup, remaining seconds, and the active planner/path. `direct/` and `grouped/` contain raw timings, plans, outputs, and correctness checks. Focused five-run grouped benchmarks are in `GROUPED-BENCHMARK.md`.
