# Simple final count benchmark

Q16 with Odyssey session pooling, tuned PAX, and `work_mem=1GB`. Five executions per configuration; hot is the minimum of runs two through five. Stock and vector outputs match exactly.

| Planner | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | ---: | ---: | ---: |
| Postgres | 54.433 | 13.683 | 3.98x |
| ORCA | 56.050 | 16.383 | 3.42x |
