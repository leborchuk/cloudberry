# PAX min/max and Bloom filter experiment

All three configurations ran through the same Odyssey session pool. `base` is `hits_pax` without min/max or Bloom options. `stats_off` and `stats_on` use the separate `hits_pax_stats` copy with identical rows, distribution, and compression, with `pax.enable_sparse_filter` disabled and enabled respectively. The copy has min/max on 16 predicate columns and Bloom filters on `UserID`, `RefererHash`, and `URLHash`.

Times are the minimum of runs two and three, in milliseconds. Speedup is baseline divided by measured time, so values above 1.0 are improvements.

| Planner | Vector | Base total | Stats off total | Stats on total | On/off speedup | On/base speedup |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Postgres | off | 5980.079 | 6123.741 | 5824.960 | 1.051x | 1.027x |
| Postgres | on | 5696.480 | 5832.802 | 5633.173 | 1.035x | 1.011x |
| ORCA | off | 5977.795 | 6165.332 | 5815.869 | 1.060x | 1.028x |
| ORCA | on | 5755.305 | 6230.182 | 6048.842 | 1.030x | 0.951x |

## Predicate candidates (Postgres planner)

| Query | Vector | Base | Stats off | Stats on | On/off speedup |
| --- | --- | ---: | ---: | ---: | ---: |
| q01 | off | 30.014 | 30.607 | 21.164 | 1.45x |
| q01 | on | 1.996 | 1.730 | 1.529 | 1.13x |
| q02 | off | 28.210 | 25.198 | 16.977 | 1.48x |
| q02 | on | 6.164 | 4.733 | 4.354 | 1.09x |
| q11 | off | 30.384 | 24.023 | 25.523 | 0.94x |
| q11 | on | 22.866 | 22.030 | 26.693 | 0.83x |
| q12 | off | 38.536 | 36.423 | 39.538 | 0.92x |
| q12 | on | 35.472 | 34.169 | 31.953 | 1.07x |
| q13 | off | 40.030 | 39.396 | 31.907 | 1.23x |
| q13 | on | 41.865 | 36.599 | 41.666 | 0.88x |
| q14 | off | 41.390 | 46.562 | 43.826 | 1.06x |
| q14 | on | 45.632 | 46.092 | 46.194 | 1.00x |
| q15 | off | 32.766 | 37.666 | 31.184 | 1.21x |
| q15 | on | 41.916 | 36.109 | 43.820 | 0.82x |
| q20 | off | 17.499 | 17.531 | 9.163 | 1.91x |
| q20 | on | 17.906 | 17.753 | 8.807 | 2.02x |
| q37 | off | 165.920 | 133.459 | 99.023 | 1.35x |
| q37 | on | 168.868 | 143.645 | 98.959 | 1.45x |
| q38 | off | 70.071 | 80.721 | 40.708 | 1.98x |
| q38 | on | 65.227 | 67.253 | 40.526 | 1.66x |
| q39 | off | 44.793 | 46.596 | 31.725 | 1.47x |
| q39 | on | 53.438 | 48.546 | 30.362 | 1.60x |
| q40 | off | 164.175 | 180.551 | 166.840 | 1.08x |
| q40 | on | 177.365 | 180.904 | 163.417 | 1.11x |
| q41 | off | 37.950 | 37.510 | 21.567 | 1.74x |
| q41 | on | 35.965 | 50.461 | 22.755 | 2.22x |
| q42 | off | 44.840 | 43.474 | 18.966 | 2.29x |
| q42 | on | 32.229 | 42.950 | 21.126 | 2.03x |
| q43 | off | 56.670 | 53.222 | 39.809 | 1.34x |
| q43 | on | 59.103 | 50.444 | 39.317 | 1.28x |

## Min/max and Bloom isolation

These are separate three-run Postgres-planner measurements through Odyssey. Each cell shows hot milliseconds and speedup against the original table with the same vector setting.

| Query | Vector | Min/max only | Bloom only | Combined |
| --- | --- | ---: | ---: | ---: |
| q02 | off | 20.273 (1.23x) | 28.045 (0.89x) | 17.692 (1.41x) |
| q02 | on | 4.661 (0.99x) | 6.866 (0.67x) | 4.424 (1.04x) |
| q20 | off | 8.961 (1.95x) | 17.314 (1.01x) | 15.687 (1.11x) |
| q20 | on | 15.338 (1.10x) | 20.406 (0.83x) | 9.326 (1.81x) |
| q37 | off | 105.366 (1.75x) | 173.839 (1.06x) | 101.234 (1.82x) |
| q37 | on | 104.818 (1.66x) | 169.376 (1.03x) | 101.320 (1.72x) |
| q38 | off | 37.475 (2.15x) | 81.695 (0.99x) | 38.450 (2.09x) |
| q38 | on | 37.445 (1.80x) | 83.158 (0.81x) | 37.038 (1.82x) |
| q39 | off | 24.149 (2.45x) | 58.005 (1.02x) | 29.016 (2.04x) |
| q39 | on | 24.415 (1.74x) | 57.619 (0.74x) | 26.212 (1.62x) |
| q40 | off | 172.618 (1.09x) | 193.217 (0.97x) | 152.433 (1.23x) |
| q40 | on | 167.670 (1.16x) | 187.952 (1.03x) | 166.967 (1.16x) |
| q41 | off | 21.596 (1.77x) | 51.401 (0.74x) | 24.964 (1.53x) |
| q41 | on | 20.619 (1.86x) | 44.260 (0.87x) | 20.587 (1.87x) |
| q42 | off | 24.334 (2.01x) | 36.774 (1.33x) | 23.439 (2.08x) |
| q42 | on | 21.149 (2.07x) | 34.749 (1.26x) | 22.487 (1.94x) |
| q43 | off | 41.244 (1.27x) | 53.066 (0.98x) | 35.047 (1.49x) |
| q43 | on | 40.399 (1.47x) | 56.240 (1.06x) | 39.202 (1.52x) |

## Conclusions

Min/max statistics are responsible for the consistent q37–q43 improvements. They also provide the q20 gain. Bloom-only copies did not improve q20 or q41 and were often slower; q42 improved less than with min/max alone. Do not add Bloom filters to the benchmark table based on this evidence.

Use a focused min/max list for `AdvEngineID`, `UserID`, `EventDate`, `CounterID`, `IsRefresh`, `DontCountHits`, `IsLink`, `IsDownload`, `TraficSourceID`, `RefererHash`, and `URLHash`. The experiment included five text columns, but q11–q15 had no consistent vector-mode gain and substring `LIKE` cannot use these statistics. Clustering by `CounterID, EventDate` could strengthen pruning, but requires a separate measurement because it changes physical row order.

Detailed `EXPLAIN ANALYZE` output confirms the mechanism. With sparse filtering enabled, q41 and q42 each rejected two of four files on every segment and reduced rows reaching the stock filter from about 317k to 149k on the logged segment. Q20 rejected one of four files on the logged segment. See `profile.log`.

Storage is 94,249,657 bytes for the original table, 94,257,639 for min/max only, 94,545,241 for Bloom only, and 94,553,079 for both. Min/max adds 7,982 bytes and the combined copy adds 303,422 bytes (0.32%). The combined copy loaded in 1.665 seconds; a matched original-table load was not measured, so this is not an isolated write-overhead number.

Full-suite hot totals improved 2.7% for stock Postgres and 1.1% for vector Postgres against the original table, but ORCA vector totals regressed 4.9%. Unfiltered queries showed substantial timing variation, so only predicate-level wins supported by pruning evidence should be attributed to the statistics. Keep the current narrow vector-plan eligibility unchanged.

All 43 queries succeeded in each full-suite configuration, with 516 samples per configuration. The stats-on stock/vector correctness checks and all 14 deterministic tie-breaker checks passed. The variant harness has 240 samples; official-output hashes differ only for q39–q41, whose ordering is tie-sensitive and which are covered by the deterministic full-suite checks.

Min/max supports range and equality pruning; Bloom filters support equality and `IN`. Statistics are built during writes. Raw outputs, plans, and timing samples are in `stats-on/` and `stats-off/`; the matched original-table Odyssey run is in `../odyssey/pooled/`.
