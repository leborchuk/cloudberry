# Q06 execution plans and why it remains stock

## Query

```sql
SELECT COUNT(DISTINCT SearchPhrase)
FROM hits_pax_tuned;
```

The table is distributed by `UserID`, not `SearchPhrase`. An exact global distinct count must therefore redistribute values or use another global deduplication mechanism. The current vector implementation only replaces a direct ungrouped partial aggregate over a PAX `SeqScan`; it does not replace this Motion-containing shape.

`SearchPhrase` has the deterministic `default` collation (`en_US.UTF-8`). Collation is not the reason for fallback.

## Postgres planner

With `vec_exec.mode=on` and `work_mem=1GB`:

```text
Finalize Aggregate (actual time=71.126..71.127 rows=1 loops=1)
  ->  Gather Motion 3:1  (slice1; segments: 3)
         (actual time=70.978..71.123 rows=3 loops=1)
        ->  Partial Aggregate (actual time=70.993..70.993 rows=1 loops=1)
              ->  HashAggregate (actual time=70.306..70.766 rows=6234 loops=1)
                    Group Key: searchphrase
                    ->  Redistribute Motion 3:3 (slice2; segments: 3)
                           (actual time=51.702..68.490 rows=6759 loops=1)
                          Hash Key: searchphrase
                          ->  Streaming HashAggregate
                                 (actual time=52.832..53.368 rows=6670 loops=1)
                                Group Key: searchphrase
                                ->  Seq Scan on hits_pax_tuned
                                       (actual time=0.960..26.232 rows=337015 loops=1)
Planning Time: 0.058 ms
Memory used: 128000kB
Memory wanted: 2964kB
Optimizer: Postgres query optimizer
Execution Time: 71.371 ms
```

Postgres first performs local distinct aggregation, redistributes the remaining keys, and performs global aggregation. There is no `VecAgg` because the eligible direct `SeqScan -> Partial Aggregate` shape is not present. Vector-off has the same operators and takes 63.446 ms in this run. The difference is timing variation, not a vector effect.

## ORCA planner

With `vec_exec.mode=on` and `work_mem=1GB`:

```text
Finalize Aggregate (actual time=291.858..291.860 rows=1 loops=1)
  ->  Gather Motion 3:1 (slice1; segments: 3)
         (actual time=270.695..291.825 rows=3 loops=1)
        ->  Partial Aggregate (actual time=273.472..273.473 rows=1 loops=1)
              ->  Redistribute Motion 3:3 (slice2; segments: 3)
                     (actual time=2.255..187.424 rows=950083 loops=1)
                    Hash Key: searchphrase
                    ->  Seq Scan on hits_pax_tuned
                           (actual time=0.906..20.299 rows=337015 loops=1)
Planning Time: 3.150 ms
Memory used: 128000kB
Optimizer: GPORCA
Execution Time: 292.090 ms
```

ORCA redistributes rows directly without the local `Streaming HashAggregate`. Its Motion handles 950,083 rows on the shown segment, which is substantially more data movement than Postgres's 6,759 rows. Vector-off uses the same plan and takes 504.910 ms in this run.

## Meaning of the 1GB setting

The Postgres hash operators report about 1,233 kB of work memory wanted, so a 1GB setting does not create a spill problem to solve. It cannot remove redistribution or make the plan eligible for the direct vector path.

A future generalized optimization needs distributed distinct support that replaces the existing local/global operators while preserving their exact semantics and stage boundaries. It cannot insert a new deduplication stage merely to make the direct q05 fast path applicable.

The four raw `EXPLAIN ANALYZE` outputs are in `q06-explain.txt`.
