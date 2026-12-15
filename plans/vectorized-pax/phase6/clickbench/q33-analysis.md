# Q33 execution-plan regression analysis

Update after review: the aggregate rewrite that introduced this additional local stage has been removed. Q33 now retains the stock HashAggregate and Seq Scan under both planners with `vec_exec.mode=on`. The analysis below is the preserved pre-fix diagnosis.

Q33 has the largest absolute regression in the full-suite run and is tied for the worst ratio:

```sql
SELECT WatchID, ClientIP, COUNT(*) AS c, SUM(IsRefresh), AVG(ResolutionWidth)
FROM hits_pax
GROUP BY WatchID, ClientIP
ORDER BY c DESC
LIMIT 10;
```

The complete `EXPLAIN (ANALYZE, VERBOSE, COSTS, BUFFERS, TIMING, SUMMARY)` output for both planners and both vector modes is in `q33-explain.txt`. The times below are from those single EXPLAIN ANALYZE executions, so they differ from the three-run hot timings in `RESULTS.md`.

## End-to-end comparison

| Planner | Stock execution | Vector execution | Slowdown |
| --- | ---: | ---: | ---: |
| Postgres | 542.021 ms | 1066.577 ms | 1.97x |
| ORCA | 600.769 ms | 1031.428 ms | 1.72x |

## ORCA stock plan

```text
Limit
  actual 592.907..592.910 ms, rows=10
  -> Gather Motion 3:1
       -> Limit
          -> Sort: count(*) DESC
             actual 577.009..577.010 ms, rows=10
             top-N heapsort, 75 kB
             -> HashAggregate
                Group Key: watchid, clientip
                actual 132.981..471.567 ms, rows=333623
                333623 groups, 5 batches, 194784 spill partitions
                disk usage: 2752 kB
                temp read=168, written=370 pages
                -> Redistribute Motion 3:3
                   Hash Key: watchid, clientip
                   tuple width: 16 bytes
                   actual 0.200..33.666 ms, rows=333623
                   -> Seq Scan on hits_pax
                      actual 2.416..40.941 ms, rows=337015
                      temp I/O: none

Execution Time: 600.769 ms
```

## ORCA vector plan

```text
Limit
  actual 1023.740..1023.745 ms, rows=10
  -> Gather Motion 3:1
       -> Limit
          -> Sort: count(*) DESC
             actual 1016.711..1016.712 ms, rows=10
             top-N heapsort, 75 kB
             -> Finalize HashAggregate
                Group Key: watchid, clientip
                actual 866.190..987.147 ms, rows=333623
                333623 groups, 5 batches, 194784 spill partitions
                disk usage: 6432 kB
                temp read=400, written=885 pages
                -> Redistribute Motion 3:3
                   Hash Key: watchid, clientip
                   tuple width: 40 bytes
                   actual 645.004..721.952 ms, rows=333623
                   -> Custom Scan (Vectorized Region) on hits_pax
                      Operators: VecScan(pax) -> VecHashAgg(count, sum, avg)
                      Boundary: group keys and stock partial aggregate states
                      actual 678.417..752.729 ms, rows=337015
                      temp read=7499, written=7499 pages

Execution Time: 1031.428 ms
```

The vector region's 7499 read and 7499 written pages are about 58.6 MiB in each direction at 8 KiB per page. This is separate from the final aggregate's spill I/O.

## Cause

1. **Local aggregation has no row-reduction benefit.** The vector region returns 337015 rows from 337015 scanned rows on the displayed segment. `(WatchID, ClientIP)` is nearly unique within each segment. The final aggregate still produces 333623 groups after redistribution.
2. **The plan performs two expensive hash aggregations.** Stock scans narrow rows and aggregates once after redistribution. Vector execution hashes locally, spills, redistributes, and hashes again at the final stage.
3. **Vector spill I/O is much larger.** The region reads and writes 7499 temporary pages. The final aggregate also writes 6432 kB instead of 2752 kB because partial states are wider than raw input rows.
4. **Motion carries 2.5x wider rows with no cardinality reduction.** Width increases from 16 to 40 bytes while the row count stays at 333623 after redistribution.
5. **The regression is not the top-N sort.** Both plans use a 75 kB top-N heap and produce ten rows. Almost all additional time is below the final Sort.

## Required optimization

The aggregate rewrite must consider expected row reduction. For this plan, estimated groups equal estimated input rows, so it should refuse the local `VecHashAgg` split and retain `VecScan -> stock HashAggregate`. A selectivity threshold based on `numGroups / input_rows` would reject this shape before execution.

For shapes with useful local reduction, the remaining work is to reduce per-group allocation and spill volume, make final group processing streaming, and narrow partial-state transport. Those improvements do not change the conclusion for q33: local aggregation is the wrong plan when it cannot reduce rows.
