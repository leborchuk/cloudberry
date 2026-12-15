# Grouped vector aggregate benchmark

Odyssey session pooling, the tuned PAX table, and `work_mem=1GB`. Each configuration has five executions; hot is the minimum of runs two through five. All stock/vector outputs match exactly.

| Query | Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | --- | ---: | ---: | ---: |
| q08 | Postgres | 16.044 | 5.334 | 3.01x |
| q13 | ORCA | 44.854 | 18.764 | 2.39x |
| q28_postgres | Postgres | 109.691 | 63.009 | 1.74x |
| q28_orca | ORCA | 127.479 | 65.000 | 1.96x |
| q36 | Postgres | 70.645 | 49.793 | 1.42x |
