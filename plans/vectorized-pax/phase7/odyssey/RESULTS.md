# Direct versus Odyssey ClickBench comparison

The same one-million-row `hits_pax` table and current vector executor were used. Both paths ran all 43 queries under both planners with vectorization off/on. Each timing is the minimum of runs two and three in one `psql` session; first runs are also retained.

Odyssey 1.7.0-rc1 (`e9f620f`) listened on `127.0.0.1:16432` and routed to coordinator `127.0.0.1:15350` with session pooling. Two separate clients observed the same coordinator backend PID, proving server-connection reuse.

A ratio above 1.0 means Odyssey is slower. This sequential single-client experiment measures proxy overhead; it does not measure the connection-scaling benefit expected under many concurrent clients.

| Planner | Vector | Direct hot total (ms) | Odyssey hot total (ms) | Total ratio | Geometric-mean ratio |
| --- | --- | ---: | ---: | ---: | ---: |
| Postgres | off | 5920.357 | 5980.079 | 1.010x | 1.062x |
| Postgres | on | 6022.943 | 5696.480 | 0.946x | 1.011x |
| ORCA | off | 6290.563 | 5977.795 | 0.950x | 0.974x |
| ORCA | on | 6068.709 | 5755.305 | 0.948x | 0.973x |

## Largest hot-time increases

| Query | Planner | Vector | Direct (ms) | Odyssey (ms) | Ratio |
| --- | --- | --- | ---: | ---: | ---: |
| q10 | off | off | 138.674 | 364.033 | 2.625x |
| q07 | off | on | 1.817 | 3.141 | 1.729x |
| q02 | off | on | 3.841 | 6.164 | 1.605x |
| q27 | off | off | 25.968 | 41.352 | 1.592x |
| q08 | off | on | 12.093 | 18.694 | 1.546x |
| q01 | off | off | 20.225 | 30.014 | 1.484x |
| q26 | off | off | 23.039 | 33.131 | 1.438x |
| q19 | off | off | 146.886 | 209.895 | 1.429x |
| q04 | off | off | 21.792 | 30.881 | 1.417x |
| q26 | on | on | 24.387 | 34.413 | 1.411x |

## Correctness

Both paths produced 172 successful outputs and 516 timing samples. Stock/vector outputs matched exactly in every non-tied configuration, and all 14 deterministic tie-breaker checks passed in each path.

Raw samples, summaries, plans, outputs, and validation results are in `direct/` and `pooled/`. `comparison.csv` contains every first-run and hot-time pair.
