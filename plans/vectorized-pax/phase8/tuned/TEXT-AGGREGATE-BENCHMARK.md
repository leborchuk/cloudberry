# Text aggregate and selective scan benchmark

Odyssey session pooling, tuned PAX, and `work_mem=1GB`. Five executions per configuration; hot is the minimum of runs two through five. All stock/vector outputs match exactly.

| Query | Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | --- | ---: | ---: | ---: |
| q21_postgres | Postgres | 56.842 | 40.435 | 1.41x |
| q21_orca | ORCA | 60.331 | 41.956 | 1.44x |
| q22_postgres | Postgres | 61.935 | 41.820 | 1.48x |
| q22_orca | ORCA | 66.183 | 46.290 | 1.43x |
| q23_postgres | Postgres | 122.402 | 82.308 | 1.49x |
| q23_orca | ORCA | 127.466 | 89.345 | 1.43x |
