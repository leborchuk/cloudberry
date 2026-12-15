# String filter and length benchmark

Odyssey session pooling, tuned PAX, and `work_mem=1GB`. Five executions per configuration; hot is the minimum of runs two through five. All stock/vector outputs match exactly.

| Query | Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | --- | ---: | ---: | ---: |
| q24_postgres | Postgres | 282.151 | 142.578 | 1.98x |
| q24_orca | ORCA | 277.328 | 146.835 | 1.89x |
| q28_postgres | Postgres | 122.930 | 63.666 | 1.93x |
| q28_orca | ORCA | 116.056 | 65.709 | 1.77x |
