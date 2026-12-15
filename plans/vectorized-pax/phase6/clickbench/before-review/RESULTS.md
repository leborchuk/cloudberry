# Full ClickBench run on the one-million-row PAX subset

Source: [official Cloudberry ClickBench queries](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/queries.sql), with the table name changed to `hits_pax`.

Protocol: three same-session executions; hot is the minimum of runs two and three, in milliseconds. The first run is retained in `timings.csv` and is not a page-cache-dropped cold run. Every query ran with Postgres/ORCA and vectorization off/on.

| Query | Postgres stock | Postgres vector | Speedup | ORCA stock | ORCA vector | Speedup | Exact match |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| q01 | 28.278 | 1.813 | 15.60x | 22.759 | 2.486 | 9.15x | yes |
| q02 | 26.736 | 7.499 | 3.57x | 22.959 | 6.181 | 3.71x | yes |
| q03 | 25.006 | 2.814 | 8.89x | 27.487 | 4.267 | 6.44x | yes |
| q04 | 26.100 | 1.990 | 13.12x | 27.965 | 4.895 | 5.71x | yes |
| q05 | 139.818 | 8.171 | 17.11x | 148.767 | 10.109 | 14.72x | yes |
| q06 | 58.589 | 26.300 | 2.23x | 247.562 | 31.893 | 7.76x | yes |
| q07 | 22.622 | 2.072 | 10.92x | 25.619 | 5.110 | 5.01x | yes |
| q08 | 18.110 | 5.701 | 3.18x | 21.767 | 7.837 | 2.78x | yes |
| q09 | 64.230 | 28.409 | 2.26x | 75.327 | 36.056 | 2.09x | yes |
| q10 | 158.404 | 416.658 | 0.38x | 94.946 | 54.682 | 1.74x | yes |
| q11 | 31.401 | 31.592 | 0.99x | 29.795 | 38.271 | 0.78x | tie-verified |
| q12 | 29.716 | 33.748 | 0.88x | 38.554 | 44.119 | 0.87x | yes |
| q13 | 45.356 | 52.564 | 0.86x | 41.072 | 51.139 | 0.80x | yes |
| q14 | 42.047 | 55.665 | 0.76x | 42.062 | 64.865 | 0.65x | yes |
| q15 | 42.453 | 43.593 | 0.97x | 43.121 | 44.895 | 0.96x | yes |
| q16 | 54.627 | 103.806 | 0.53x | 41.110 | 104.850 | 0.39x | yes |
| q17 | 75.851 | 171.139 | 0.44x | 87.795 | 194.032 | 0.45x | yes |
| q18 | 56.815 | 148.497 | 0.38x | 67.849 | 157.555 | 0.43x | yes |
| q19 | 192.852 | 164.102 | 1.18x | 146.181 | 378.036 | 0.39x | yes |
| q20 | 17.542 | 6.499 | 2.70x | 18.244 | 4.811 | 3.79x | yes |
| q21 | 68.995 | 93.543 | 0.74x | 71.815 | 91.969 | 0.78x | yes |
| q22 | 67.396 | 109.383 | 0.62x | 75.028 | 103.864 | 0.72x | yes |
| q23 | 129.246 | 251.247 | 0.51x | 135.502 | 247.423 | 0.55x | yes |
| q24 | 304.561 | 787.704 | 0.39x | 314.287 | 788.832 | 0.40x | yes |
| q25 | 27.588 | 49.256 | 0.56x | 27.099 | 49.772 | 0.54x | yes |
| q26 | 30.038 | 42.126 | 0.71x | 25.741 | 48.971 | 0.53x | yes |
| q27 | 28.010 | 54.713 | 0.51x | 27.495 | 48.613 | 0.57x | yes |
| q28 | 132.536 | 298.055 | 0.44x | 133.272 | 306.744 | 0.43x | yes |
| q29 | 1980.138 | 1979.989 | 1.00x | 1980.106 | 1985.574 | 1.00x | yes |
| q30 | 244.178 | 436.397 | 0.56x | 271.878 | 467.568 | 0.58x | yes |
| q31 | 45.900 | 46.887 | 0.98x | 46.767 | 56.792 | 0.82x | yes |
| q32 | 45.098 | 67.272 | 0.67x | 47.053 | 78.788 | 0.60x | tie-verified |
| q33 | 381.401 | 990.705 | 0.38x | 406.593 | 980.595 | 0.41x | tie-verified |
| q34 | 217.438 | 356.339 | 0.61x | 240.479 | 357.437 | 0.67x | yes |
| q35 | 172.616 | 356.966 | 0.48x | 250.719 | 194.730 | 1.29x | yes |
| q36 | 78.866 | 101.404 | 0.78x | 82.392 | 128.277 | 0.64x | yes |
| q37 | 172.438 | 147.113 | 1.17x | 165.976 | 257.604 | 0.64x | yes |
| q38 | 78.614 | 95.740 | 0.82x | 75.560 | 192.367 | 0.39x | yes |
| q39 | 54.388 | 48.960 | 1.11x | 55.283 | 54.948 | 1.01x | tie-verified |
| q40 | 196.235 | 212.465 | 0.92x | 215.271 | 227.259 | 0.95x | tie-verified |
| q41 | 34.682 | 31.955 | 1.09x | 43.244 | 34.189 | 1.26x | tie-verified |
| q42 | 43.410 | 21.351 | 2.03x | 38.758 | 27.838 | 1.39x | yes |
| q43 | 58.018 | 28.941 | 2.00x | 53.601 | 34.481 | 1.55x | yes |

## Aggregate timing

- Postgres: geometric-mean per-query speedup **1.18x**; total hot time 5748.343 -> 7921.143 ms.
- ORCA: geometric-mean per-query speedup **1.11x**; total hot time 6054.860 -> 8010.724 ms.

The geometric mean is the unweighted mean of stock/vector ratios on this subset. It is not the official ClickBench Combined score, which requires all systems, cold runs, load time, and data size.

## Correctness and coverage

- Exact stock/vector output matches under both planners: **37/43**.
- Additional deterministic tie-breaker checks passed under both planners: **7/7**.
- Missing or failed timing configurations: **0**.
- `results.json` stores every output and error; `plans.txt` stores every plan; `timings.csv` stores all 516 timing samples.

All 43 queries are validated: 37 have byte-identical official output, and 6 have byte-identical deterministic variants with explicit tie-breakers.
