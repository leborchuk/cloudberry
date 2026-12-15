# Full ClickBench run on the one-million-row PAX subset

Source: [official Cloudberry ClickBench queries](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/queries.sql), with the table name changed to `hits_pax`.

Protocol: three same-session executions; hot is the minimum of runs two and three, in milliseconds. The first run is retained in `timings.csv` and is not a page-cache-dropped cold run. Every query ran with Postgres/ORCA and vectorization off/on.

| Query | Postgres stock | Postgres vector | Speedup | ORCA stock | ORCA vector | Speedup | Exact match |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| q01 | 20.850 | 1.253 | 16.64x | 25.340 | 2.416 | 10.49x | yes |
| q02 | 21.266 | 4.043 | 5.26x | 24.032 | 5.775 | 4.16x | yes |
| q03 | 30.412 | 1.794 | 16.95x | 27.298 | 3.683 | 7.41x | yes |
| q04 | 23.232 | 3.017 | 7.70x | 24.816 | 5.262 | 4.72x | yes |
| q05 | 152.421 | 135.638 | 1.12x | 86.125 | 147.382 | 0.58x | yes |
| q06 | 57.836 | 56.777 | 1.02x | 136.516 | 395.236 | 0.35x | yes |
| q07 | 22.157 | 2.951 | 7.51x | 25.358 | 3.281 | 7.73x | yes |
| q08 | 19.477 | 18.014 | 1.08x | 22.155 | 15.388 | 1.44x | yes |
| q09 | 53.975 | 59.277 | 0.91x | 75.327 | 68.889 | 1.09x | yes |
| q10 | 287.222 | 373.436 | 0.77x | 90.420 | 87.353 | 1.04x | yes |
| q11 | 30.275 | 26.559 | 1.14x | 23.826 | 28.351 | 0.84x | tie-verified |
| q12 | 25.384 | 25.102 | 1.01x | 31.790 | 29.181 | 1.09x | yes |
| q13 | 37.188 | 44.498 | 0.84x | 48.440 | 46.077 | 1.05x | yes |
| q14 | 47.810 | 42.541 | 1.12x | 54.544 | 45.926 | 1.19x | yes |
| q15 | 38.063 | 35.870 | 1.06x | 35.346 | 39.125 | 0.90x | yes |
| q16 | 51.190 | 49.859 | 1.03x | 50.300 | 53.687 | 0.94x | yes |
| q17 | 75.965 | 75.321 | 1.01x | 80.910 | 75.158 | 1.08x | yes |
| q18 | 50.125 | 49.110 | 1.02x | 64.440 | 62.739 | 1.03x | yes |
| q19 | 199.381 | 198.362 | 1.01x | 198.889 | 203.463 | 0.98x | yes |
| q20 | 17.987 | 17.063 | 1.05x | 18.388 | 18.567 | 0.99x | yes |
| q21 | 74.410 | 63.557 | 1.17x | 68.257 | 65.739 | 1.04x | yes |
| q22 | 63.546 | 73.454 | 0.87x | 74.948 | 73.081 | 1.03x | yes |
| q23 | 111.384 | 116.862 | 0.95x | 123.715 | 126.878 | 0.98x | yes |
| q24 | 282.276 | 277.417 | 1.02x | 293.146 | 288.614 | 1.02x | yes |
| q25 | 32.231 | 25.808 | 1.25x | 27.538 | 27.277 | 1.01x | yes |
| q26 | 29.163 | 27.914 | 1.04x | 27.296 | 24.910 | 1.10x | yes |
| q27 | 25.591 | 26.153 | 0.98x | 27.340 | 27.105 | 1.01x | yes |
| q28 | 122.647 | 125.877 | 0.97x | 126.250 | 120.726 | 1.05x | yes |
| q29 | 1952.888 | 1339.793 | 1.46x | 1978.447 | 1981.183 | 1.00x | yes |
| q30 | 227.428 | 224.457 | 1.01x | 252.025 | 236.894 | 1.06x | yes |
| q31 | 44.172 | 47.013 | 0.94x | 53.487 | 52.965 | 1.01x | yes |
| q32 | 42.919 | 43.565 | 0.99x | 55.247 | 48.781 | 1.13x | tie-verified |
| q33 | 440.310 | 421.444 | 1.04x | 432.890 | 408.842 | 1.06x | tie-verified |
| q34 | 219.849 | 224.845 | 0.98x | 229.051 | 208.371 | 1.10x | yes |
| q35 | 225.369 | 226.159 | 1.00x | 234.053 | 227.590 | 1.03x | yes |
| q36 | 74.462 | 74.360 | 1.00x | 78.368 | 79.691 | 0.98x | yes |
| q37 | 125.247 | 182.745 | 0.69x | 182.302 | 112.425 | 1.62x | yes |
| q38 | 71.892 | 77.521 | 0.93x | 70.666 | 71.996 | 0.98x | yes |
| q39 | 46.275 | 46.268 | 1.00x | 60.662 | 61.177 | 0.99x | yes |
| q40 | 182.142 | 179.274 | 1.02x | 185.724 | 205.852 | 0.90x | tie-verified |
| q41 | 43.045 | 48.541 | 0.89x | 46.043 | 42.042 | 1.10x | tie-verified |
| q42 | 40.107 | 39.618 | 1.01x | 45.300 | 38.129 | 1.19x | yes |
| q43 | 50.089 | 50.363 | 0.99x | 53.957 | 50.132 | 1.08x | yes |

## Aggregate timing

- Postgres: geometric-mean per-query speedup **1.31x**; total hot time 5789.658 -> 5183.493 ms.
- ORCA: geometric-mean per-query speedup **1.25x**; total hot time 5870.972 -> 5917.339 ms.

The geometric mean is the unweighted mean of stock/vector ratios on this subset. It is not the official ClickBench Combined score, which requires all systems, cold runs, load time, and data size.

## Correctness and coverage

- Exact stock/vector output matches under both planners: **38/43**.
- Additional deterministic tie-breaker checks passed under both planners: **7/7**.
- Missing or failed timing configurations: **0**.
- `results.json` stores every output and error; `plans.txt` stores every plan; `timings.csv` stores all 516 timing samples.

All 43 queries are validated: 38 have byte-identical official output, and 5 have byte-identical deterministic variants with explicit tie-breakers.
