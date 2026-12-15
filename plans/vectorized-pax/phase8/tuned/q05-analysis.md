# Q05 before generalized exact distinct aggregation

This document records the pre-implementation diagnosis. The current implementation and results are in [DISTINCT.md](DISTINCT.md).

## Query

```sql
SELECT COUNT(DISTINCT UserID)
FROM hits_pax_tuned;
```

The tuned table contains min/max statistics on `UserID`, but the query has no `WHERE` clause. Every row must be examined to compute the exact distinct count, so min/max and Bloom statistics cannot eliminate any work. Odyssey reuses connections but cannot reduce the distinct aggregation CPU cost.

The decisive fact is that both vector settings produce the **same stock execution plan**. `VecSupportedAggregate` rejects `aggdistinct` in `contrib/pax_storage/src/cpp/access/vec_exec.cc:602-606`. There is no `VecAgg` or other vector node to accelerate.

## Actual plan and timings

This is the `EXPLAIN (ANALYZE, COSTS OFF, BUFFERS, TIMING ON)` output with `vec_exec.mode=on` through Odyssey:

```text
Finalize Aggregate (actual time=157.477..157.478 rows=1 loops=1)
  ->  Gather Motion 3:1  (slice1; segments: 3) (actual time=151.003..157.470 rows=3 loops=1)
        ->  Partial Aggregate (actual time=150.654..150.655 rows=1 loops=1)
              Buffers: shared hit=9
              ->  Seq Scan on hits_pax_tuned (actual time=0.337..23.206 rows=337015 loops=1)
                    Buffers: shared hit=9
Planning Time: 0.053 ms
  (slice0)    Executor memory: 34K bytes.
  (slice1)    Executor memory: 12290K bytes avg x 3x(0) workers, 12290K bytes max (seg0).
Memory used:  128000kB
Optimizer: Postgres query optimizer
Execution Time: 158.684 ms
```

With `vec_exec.mode=off`, the plan is identical and the execution time is 129.820 ms:

```text
Finalize Aggregate (actual time=127.869..127.870 rows=1 loops=1)
  ->  Gather Motion 3:1  (slice1; segments: 3) (actual time=125.845..127.860 rows=3 loops=1)
        ->  Partial Aggregate (actual time=126.937..126.938 rows=1 loops=1)
              ->  Seq Scan on hits_pax_tuned (actual time=0.858..25.100 rows=337015 loops=1)
Planning Time: 0.071 ms
Execution Time: 129.820 ms
```

The shown segment reads 337,015 rows in about 23 ms. Partial distinct aggregation finishes at about 151 ms, so roughly 127 ms is spent on the distinct partial state and its hash table. Gather Motion transfers three partial states and finalization produces one result. The 129.820 ms versus 158.684 ms difference is therefore not a vector-executor effect: the plans and operators are the same. The full-suite direct/tuned values (141.971/155.916 ms) likewise should not be interpreted as an optimization or regression without more repetitions.

The raw output for both settings is saved in `q05-explain.txt`.

## DataFusion-engine comparison

The following values are published results on the full 99,997,497-row dataset. Hot time is the minimum of runs two and three. Only same-machine comparisons should be made; the local one-million-row Cloudberry times above are not directly comparable with these full-scale results.

| Engine | Machine | Q05 hot time | Comparison with published Cloudberry |
| --- | --- | ---: | --- |
| DataFusion 54, single Parquet | c8g.metal-48xl | 0.099 s | Cloudberry is 21.85x slower (2.163 / 0.099) |
| Spark-Comet (DataFusion) | c8g.metal-48xl | 5.430 s | Cloudberry is 2.51x faster (5.430 / 2.163) |
| Published Cloudberry | c8g.metal-48xl | 2.163 s | baseline |
| DataFusion 54, single Parquet | c6a.4xlarge | 0.639 s | no published Cloudberry result on this machine |
| Spark-Comet (DataFusion) | c6a.4xlarge | 5.475 s | no published Cloudberry result on this machine |
| Stock Spark | c6a.4xlarge | 6.636 s | Spark-Comet is 1.21x faster than stock Spark |

Sources: [DataFusion c8g](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c8g.metal-48xl.json), [DataFusion c6a](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c6a.4xlarge.json), [Spark-Comet c8g](https://github.com/ClickHouse/ClickBench/blob/main/spark-comet/results/20260511/c8g.metal-48xl.json), [Spark-Comet c6a](https://github.com/ClickHouse/ClickBench/blob/main/spark-comet/results/20260511/c6a.4xlarge.json), [stock Spark c6a](https://github.com/ClickHouse/ClickBench/blob/main/spark/results/20260511/c6a.4xlarge.json), and [Cloudberry c8g](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json).

Standalone DataFusion is therefore a strong reference for the exact distinct implementation needed by Cloudberry. Spark-Comet is slower than Cloudberry on this query, which also shows that integration overhead and the surrounding execution architecture matter. Published DataFusion plans or profiles were not captured in this experiment, so the timing comparison alone does not establish which DataFusion optimization produces the 21.85x difference.

## What could improve it

A useful optimization must replace the existing partial distinct aggregate with an exact, memory-bounded vectorized distinct implementation. It must preserve the existing partial/final aggregate boundary and spill or otherwise bound memory for high-cardinality values. Adding a separate local deduplication stage is excluded by the project constraint. Until such a replacement is available and profitable, q05 correctly remains on the stock plan and receives 1.0x projected speedup.
