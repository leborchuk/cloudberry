# Phase 7: pooled testing, PAX statistics, and engine references

This phase keeps the Phase 6 narrow-plan eligibility contract and changes only test setup, table statistics, and the optional kernel implementation. No local aggregation, deduplication, Motion, or other plan stage is inserted.

## Odyssey

[Environment and reproduction](odyssey/README.md) installs Odyssey locally, configures session pooling on `127.0.0.1:16432`, and verifies coordinator-backend reuse. The [matched direct/pooled results](odyssey/RESULTS.md) contain all 43 queries under both planners and both vector settings, with 516 samples per path.

Odyssey did not systematically improve sequential hot query time. Total ratios ranged from 0.948x to 1.010x; the least favorable per-query geometric mean was 1.062x. All outputs passed the stock/vector and deterministic tie-breaker checks. The upstream Odyssey unit suite also passed.

## PAX min/max, sparse filtering, and Bloom filters

[Reproduction](filters/README.md) and [results](filters/RESULTS.md) compare the original table, a combined-statistics copy with sparse filtering off/on, and separate min/max-only and Bloom-only copies.

Min/max gives the useful improvements: up to 2.45x on the measured q37–q43 predicate queries and about 2x on q20; q40 is more modest. Detailed plans confirm file pruning. Bloom-only execution did not improve q20 or q41 and often regressed, so Bloom is not recommended for this dataset. A focused numeric/date min/max list is recommended; text statistics and clustering need separate justification.

## Velox and DataFusion

[Velox integration and build protocol](velox/README.md) describes the optional `USE_VELOX=ON` experiment. Native remains the default. The adapter streams existing PAX Arrow batches through Velox aggregates only where PostgreSQL partial-state semantics match; unsupported shapes use the native kernel as a whole. Actual engine selection is recorded by `EXPLAIN ANALYZE`.

The [experiment analysis](velox/ANALYSIS.md) explains the added per-batch import and generic aggregate overhead and lists the work required for a real Velox executor. The [recorded native/Velox results](velox/RESULTS.md) pass all 11 output comparisons and all engine/plan assertions. Across eight actual Velox cases, Velox takes **1.14x** native time by geometric mean. Text count is 6.492 ms versus 4.571 ms native; count/sum is 2.634 ms versus 2.100 ms; only count-star slightly favors Velox in this run (3.278 versus 3.570 ms). The experiment does not justify replacing the native kernel.

[Published references](references/RESULTS.md) include DataFusion 54, Velox/Axiom, ClickHouse, Spark-Comet, Spark-Gluten, and Spark-Velox. On the full-dataset `c8g.metal-48xl` result, DataFusion has a 4.14x hot geometric-mean ratio to ClickHouse and Velox/Axiom has 17.56x; DataFusion is faster on all 43 queries. On `c6a.4xlarge`, the two Velox Spark integrations have a 0.75x geometric-mean time ratio to stock Spark, while Comet is 1.05x. These references motivate measuring integration overhead and do not predict the local PAX result by themselves.

Direct external result links:

- DataFusion on [c8g.metal-48xl](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c8g.metal-48xl.json) and [c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c6a.4xlarge.json).
- Velox/Axiom on [c8g.metal-48xl](https://github.com/ClickHouse/ClickBench/blob/main/velox/results/20261212/c8g.metal-48xl.json) and [c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/velox/results/20261212/c6a.4xlarge.json).
- DataFusion through [Spark-Comet on c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/spark-comet/results/20260511/c6a.4xlarge.json).
- Velox through [Spark-Gluten on c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/spark-gluten/results/20260511/c6a.4xlarge.json) and [Spark-Velox on c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/spark-velox/results/20260510/c6a.4xlarge.json).

Raw data, plans, outputs, build logs, and analysis scripts are retained in each subdirectory.

## Final verification

- The native build with `USE_VELOX=OFF` succeeds.
- The optional PAX+Velox build and cluster restart succeed after the shared-gflags and leaf-pool fixes.
- All 11 native/Velox output comparisons and all engine/plan assertions pass, including filtered, null, empty, date, text, and fallback cases.
- The latest native-only PAX library is restored after the experiment.
- Direct and Odyssey connections both return the correct count with `vec_exec.engine=native`.
- All four existing PAX vector regression tests pass after restoration; see `velox/native-regression.log`.
- Scoped `git diff --check` passes and no Python cache artifacts remain.
