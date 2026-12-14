# Native versus Velox aggregate experiment

All queries ran through Odyssey with the Postgres planner and the current PAX scan. Each engine had five same-session executions. Hot is the minimum of runs two through five. Engine objects are opened during every execution; process-wide Velox registration was warmed by the preceding correctness checks.

| Query | Native hot (ms) | Velox hot (ms) | Native/Velox | Output match |
| --- | ---: | ---: | ---: | :---: |
| count_star | 3.570 | 3.278 | 1.09x | yes |
| filtered_count_sum | 4.521 | 4.534 | 1.00x | yes |
| count_sum | 2.100 | 2.634 | 0.80x | yes |
| count_text | 4.571 | 6.492 | 0.70x | yes |
| minmax_date | 2.903 | 3.181 | 0.91x | yes |
| minmax_int8 | 2.998 | 3.705 | 0.81x | yes |
| avg_fallback | 2.474 | 2.684 | 0.92x | yes |
| mixed_types | 0.390 | 0.481 | 0.81x | yes |
| filtered_nulls | 0.234 | 0.278 | 0.84x | yes |
| empty_result | 0.416 | 0.446 | 0.93x | yes |
| empty_hits | 4.888 | 4.992 | 0.98x | yes |

Across the 8 actual Velox cases, the geometric-mean native/Velox ratio is **0.88x**; Velox takes **1.14x** the native time. Cases favoring Velox in this run: `count_star`.

`avg_fallback` contains an unsupported PostgreSQL wide-integer average and therefore uses the native aggregate as a whole. `filtered_nulls` and `empty_result` use stock one-phase plans on the small table. `empty_hits` exercises an empty selection through Velox on the large table.

Raw samples are in `timings.csv`; full outputs and errors are in `results.json`; `plans.txt` records the actual kernel selected by `EXPLAIN ANALYZE`.
