# Vector arithmetic benchmark

Q30 with Postgres planner, Odyssey session pooling, and `work_mem=1GB`. Five executions; hot is the minimum of runs two through five. Stock and vector outputs match exactly.

| Stock hot (ms) | Vector hot (ms) | Speedup |
| ---: | ---: | ---: |
| 224.916 | 61.018 | 3.69x |
