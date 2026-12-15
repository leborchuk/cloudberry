# Published DataFusion and Velox ClickBench references

Source: ClickHouse/ClickBench commit `09dbf7cc0e4aa0ca56a3ef2ea6194d335741f272`, results dated 2026-12-12. Each hot time is the minimum of runs two and three on the full 99,997,497-row Parquet dataset. DataFusion 54.0.0 and Velox through Axiom query a single Parquet file in place. Velox uses Axiom commit `717cf92d970bae3e2803abaacf987345cfb01a2b` and Velox `3221d03fc546a290c01b6a511068f7d8bc148365`.

These are same-machine references, not measurements of the Cloudberry extension. The local suite uses a one-million-row PAX subset, so absolute local and published times must not be compared directly.

## c8g.metal-48xl

| System | Hot total (s) | Geometric mean vs ClickHouse | Queries within 2x ClickHouse |
| --- | ---: | ---: | ---: |
| ClickHouse | 1.780 | 1.000x | 43/43 |
| DataFusion | 8.954 | 4.14x | 2/43 |
| Velox/Axiom | 31.988 | 17.56x | 0/43 |

Velox/Axiom is **4.24x DataFusion** by geometric-mean per-query hot-time ratio, including the official 10 ms smoothing constant. DataFusion is faster on 43/43 queries.

| Query | ClickHouse (s) | DataFusion (s) | Velox (s) | DataFusion/CH | Velox/CH | Velox/DF |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| q01 | 0.001 | 0.001 | 0.234 | 1.00x | 22.18x | 22.18x |
| q02 | 0.001 | 0.077 | 0.250 | 7.91x | 23.64x | 2.99x |
| q03 | 0.001 | 0.059 | 0.261 | 6.27x | 24.64x | 3.93x |
| q04 | 0.001 | 0.045 | 0.286 | 5.00x | 26.91x | 5.38x |
| q05 | 0.014 | 0.099 | 0.543 | 4.54x | 23.04x | 5.07x |
| q06 | 0.033 | 0.129 | 1.860 | 3.23x | 43.49x | 13.45x |
| q07 | 0.002 | 0.001 | 0.236 | 0.92x | 20.50x | 22.36x |
| q08 | 0.006 | 0.066 | 0.280 | 4.75x | 18.13x | 3.82x |
| q09 | 0.050 | 0.132 | 0.985 | 2.37x | 16.58x | 7.01x |
| q10 | 0.050 | 0.224 | 1.170 | 3.90x | 19.67x | 5.04x |
| q11 | 0.023 | 0.112 | 0.515 | 3.70x | 15.91x | 4.30x |
| q12 | 0.024 | 0.117 | 0.649 | 3.74x | 19.38x | 5.19x |
| q13 | 0.061 | 0.160 | 0.566 | 2.39x | 8.11x | 3.39x |
| q14 | 0.072 | 0.248 | 1.020 | 3.15x | 12.56x | 3.99x |
| q15 | 0.063 | 0.171 | 0.817 | 2.48x | 11.33x | 4.57x |
| q16 | 0.024 | 0.115 | 0.567 | 3.68x | 16.97x | 4.62x |
| q17 | 0.074 | 0.217 | 1.100 | 2.70x | 13.21x | 4.89x |
| q18 | 0.008 | 0.231 | 1.060 | 13.39x | 59.44x | 4.44x |
| q19 | 0.082 | 0.416 | 1.350 | 4.63x | 14.78x | 3.19x |
| q20 | 0.002 | 0.078 | 0.254 | 7.33x | 22.00x | 3.00x |
| q21 | 0.042 | 0.213 | 0.687 | 4.29x | 13.40x | 3.13x |
| q22 | 0.019 | 0.284 | 0.639 | 10.14x | 22.38x | 2.21x |
| q23 | 0.064 | 0.423 | 0.984 | 5.85x | 13.43x | 2.30x |
| q24 | 0.025 | 1.179 | 1.750 | 33.97x | 50.29x | 1.48x |
| q25 | 0.009 | 0.122 | 0.375 | 6.95x | 20.26x | 2.92x |
| q26 | 0.005 | 0.096 | 0.328 | 7.07x | 22.53x | 3.19x |
| q27 | 0.008 | 0.126 | 0.365 | 7.56x | 20.83x | 2.76x |
| q28 | 0.020 | 0.243 | 0.824 | 8.43x | 27.80x | 3.30x |
| q29 | 0.202 | 0.854 | 1.890 | 4.08x | 8.96x | 2.20x |
| q30 | 0.008 | 0.057 | 1.150 | 3.72x | 64.44x | 17.31x |
| q31 | 0.041 | 0.159 | 0.660 | 3.31x | 13.14x | 3.96x |
| q32 | 0.066 | 0.198 | 0.797 | 2.74x | 10.62x | 3.88x |
| q33 | 0.139 | 0.503 | 1.130 | 3.44x | 7.65x | 2.22x |
| q34 | 0.192 | 0.544 | 1.470 | 2.74x | 7.33x | 2.67x |
| q35 | 0.204 | 0.544 | 1.500 | 2.59x | 7.06x | 2.73x |
| q36 | 0.017 | 0.101 | 0.919 | 4.11x | 34.41x | 8.37x |
| q37 | 0.024 | 0.107 | 0.363 | 3.44x | 10.97x | 3.19x |
| q38 | 0.015 | 0.076 | 0.376 | 3.44x | 15.44x | 4.49x |
| q39 | 0.015 | 0.077 | 0.338 | 3.48x | 13.92x | 4.00x |
| q40 | 0.046 | 0.192 | 0.633 | 3.61x | 11.48x | 3.18x |
| q41 | 0.010 | 0.053 | 0.276 | 3.15x | 14.30x | 4.54x |
| q42 | 0.009 | 0.055 | 0.262 | 3.42x | 14.32x | 4.18x |
| q43 | 0.008 | 0.050 | 0.269 | 3.33x | 15.50x | 4.65x |

## c6a.4xlarge

| System | Hot total (s) | Geometric mean vs ClickHouse | Queries within 2x ClickHouse |
| --- | ---: | ---: | ---: |
| ClickHouse | 9.279 | 1.000x | 43/43 |
| DataFusion | 44.943 | 5.40x | 2/43 |
| Velox/Axiom | 81.617 | 15.97x | 0/43 |

Velox/Axiom is **2.95x DataFusion** by geometric-mean per-query hot-time ratio, including the official 10 ms smoothing constant. DataFusion is faster on 41/43 queries.

| Query | ClickHouse (s) | DataFusion (s) | Velox (s) | DataFusion/CH | Velox/CH | Velox/DF |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| q01 | 0.001 | 0.001 | 0.335 | 1.00x | 31.36x | 31.36x |
| q02 | 0.001 | 0.053 | 0.362 | 5.73x | 33.82x | 5.90x |
| q03 | 0.002 | 0.070 | 0.391 | 6.67x | 33.42x | 5.01x |
| q04 | 0.002 | 0.076 | 0.412 | 7.17x | 35.17x | 4.91x |
| q05 | 0.059 | 0.639 | 1.680 | 9.41x | 24.49x | 2.60x |
| q06 | 0.167 | 0.653 | 3.820 | 3.75x | 21.64x | 5.78x |
| q07 | 0.002 | 0.001 | 0.350 | 0.92x | 30.00x | 32.73x |
| q08 | 0.008 | 0.055 | 0.368 | 3.61x | 21.00x | 5.82x |
| q09 | 0.314 | 0.755 | 2.100 | 2.36x | 6.51x | 2.76x |
| q10 | 0.351 | 0.832 | 2.350 | 2.33x | 6.54x | 2.80x |
| q11 | 0.062 | 0.204 | 1.060 | 2.97x | 14.86x | 5.00x |
| q12 | 0.072 | 0.218 | 1.120 | 2.78x | 13.78x | 4.96x |
| q13 | 0.240 | 0.722 | 1.250 | 2.93x | 5.04x | 1.72x |
| q14 | 0.250 | 1.041 | 5.630 | 4.04x | 21.69x | 5.37x |
| q15 | 0.224 | 0.732 | 1.360 | 3.17x | 5.85x | 1.85x |
| q16 | 0.081 | 0.706 | 1.500 | 7.87x | 16.59x | 2.11x |
| q17 | 0.348 | 1.430 | 2.630 | 4.02x | 7.37x | 1.83x |
| q18 | 0.010 | 1.418 | 2.530 | 71.40x | 127.00x | 1.78x |
| q19 | 0.663 | 2.772 | 4.250 | 4.13x | 6.33x | 1.53x |
| q20 | 0.002 | 0.100 | 0.393 | 9.17x | 33.58x | 3.66x |
| q21 | 0.259 | 0.952 | 1.460 | 3.58x | 5.46x | 1.53x |
| q22 | 0.067 | 1.195 | 1.320 | 15.65x | 17.27x | 1.10x |
| q23 | 0.422 | 2.932 | 1.930 | 6.81x | 4.49x | 0.66x |
| q24 | 0.032 | 9.393 | 2.360 | 223.88x | 56.43x | 0.25x |
| q25 | 0.011 | 0.419 | 0.710 | 20.43x | 34.29x | 1.68x |
| q26 | 0.005 | 0.331 | 0.568 | 22.73x | 38.53x | 1.70x |
| q27 | 0.009 | 0.428 | 0.702 | 23.05x | 37.47x | 1.63x |
| q28 | 0.081 | 1.067 | 1.910 | 11.84x | 21.10x | 1.78x |
| q29 | 1.303 | 3.854 | 10.950 | 2.94x | 8.35x | 2.84x |
| q30 | 0.007 | 0.068 | 5.160 | 4.59x | 304.12x | 66.28x |
| q31 | 0.127 | 0.714 | 1.230 | 5.28x | 9.05x | 1.71x |
| q32 | 0.188 | 0.821 | 1.490 | 4.20x | 7.58x | 1.81x |
| q33 | 1.013 | 2.547 | 4.120 | 2.50x | 4.04x | 1.62x |
| q34 | 1.339 | 3.127 | 4.300 | 2.33x | 3.19x | 1.37x |
| q35 | 1.340 | 3.117 | 4.470 | 2.32x | 3.32x | 1.43x |
| q36 | 0.065 | 0.608 | 2.180 | 8.24x | 29.20x | 3.54x |
| q37 | 0.028 | 0.178 | 0.443 | 4.95x | 11.92x | 2.41x |
| q38 | 0.016 | 0.119 | 0.368 | 4.96x | 14.54x | 2.93x |
| q39 | 0.017 | 0.126 | 0.384 | 5.04x | 14.59x | 2.90x |
| q40 | 0.060 | 0.299 | 0.585 | 4.41x | 8.50x | 1.93x |
| q41 | 0.012 | 0.061 | 0.358 | 3.23x | 16.73x | 5.18x |
| q42 | 0.010 | 0.057 | 0.366 | 3.35x | 18.80x | 5.61x |
| q43 | 0.009 | 0.052 | 0.362 | 3.26x | 19.58x | 6.00x |

## Existing Spark integrations on c6a.4xlarge

Spark and Spark-Comet results are dated 2026-05-11; Spark-Velox is dated 2026-05-10. These runs include JVM planning and Spark integration overhead and should be read separately from the embedded-engine results above.

| System | Hot total (s) | Geometric mean vs ClickHouse | Geometric mean vs stock Spark |
| --- | ---: | ---: | ---: |
| Spark | 332.372 | 83.86x | 1.00x |
| Spark (Comet) | 309.242 | 87.72x | 1.05x |
| Spark (Gluten-on-Velox) | 226.964 | 63.15x | 0.75x |
| Spark (Velox) | 224.748 | 62.61x | 0.75x |

Spark-Gluten and Spark-Velox use Velox; Spark-Comet uses DataFusion. Per-query hot times are in `spark-comparison.csv`.
## Sources and interpretation

- [DataFusion benchmark directory](https://github.com/ClickHouse/ClickBench/tree/main/datafusion): raw results for [c8g.metal-48xl](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c8g.metal-48xl.json) and [c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c6a.4xlarge.json).
- [Velox/Axiom benchmark directory](https://github.com/ClickHouse/ClickBench/tree/main/velox): raw results for [c8g.metal-48xl](https://github.com/ClickHouse/ClickBench/blob/main/velox/results/20261212/c8g.metal-48xl.json) and [c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/velox/results/20261212/c6a.4xlarge.json).
- [Spark accelerator methodology](https://github.com/ClickHouse/ClickBench/blob/main/spark/README-accelerators.md): raw results for [Spark-Comet](https://github.com/ClickHouse/ClickBench/blob/main/spark-comet/results/20260511/c6a.4xlarge.json), [Spark-Gluten-on-Velox](https://github.com/ClickHouse/ClickBench/blob/main/spark-gluten/results/20260511/c6a.4xlarge.json), and [Spark-Velox](https://github.com/ClickHouse/ClickBench/blob/main/spark-velox/results/20260510/c6a.4xlarge.json) on c6a.4xlarge.
- [ClickHouse benchmark rules](https://github.com/ClickHouse/ClickBench#results-usage-and-scoreboards) define hot runs and the 10 ms ratio smoothing.

DataFusion is the stronger published execution reference. Velox/Axiom includes SQL parsing, optimization, and execution, but excludes process startup; DataFusion follows the same embedded-CLI timing approach. The published Velox result does not support a hypothesis that replacing native kernels with Velox will automatically improve Cloudberry. Any local engine experiment should compare identical Arrow input, aggregate semantics, and single-threaded execution before considering integration cost.
