# Exact distinct benchmark

Postgres planner, Odyssey session pooling, and the tuned PAX table. Each configuration has five executions; hot is the minimum of runs two through five. All stock/vector outputs match exactly.

| Query | work_mem | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | ---: | ---: | ---: | ---: |
| q05_int8 | default | 101.608 | 6.215 | 16.35x |
| q05_int8 | 64 | 143.675 | 12.809 | 11.22x |
| q06_text | default | 58.132 | 57.041 | 1.02x |
| q06_text | 64 | 62.148 | 61.197 | 1.02x |
