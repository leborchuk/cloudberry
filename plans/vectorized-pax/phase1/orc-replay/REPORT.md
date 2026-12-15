# PAX ORC group row-reader optimization

## Result

The sequential ORC group reader now binds its projected columns once per slot descriptor, separates nullable and non-null reads, bounds visibility traversal by the group end, and reads compatible non-null `int2` and `int4` columns directly from their typed buffers. `OrcGroup` and `OrcVecGroup` share the same read-list representation checks. The vector-format implementation retains inline null storage and does not apply packed-column null offsets.

All six replay correctness cases pass, including nullable columns across deletes, a long deleted run, an invisible suffix, and an entirely invisible group. The dedicated vector regression schedule passes. The existing PAX suite remains at 31/34 with only the previously identified environment-sensitive failures: `cbdb_parallel`, `cluster`, and `db_size_functions`.

The replay shows a clear reduction in narrow and nullable/delete row-reading cost. End-to-end SQL `count(*)` latency is essentially unchanged with `vec_exec.mode=off`. The SQL profile shows less storage row glue, but the stock executor and aggregate still dominate. This supports the Phase 1 conclusion that batch execution is necessary for a large end-to-end count improvement.

## Accepted implementation

- `OrcGroup::ReadTuple` checks `current_row_index_ < GetRows()` before testing the visibility bitmap. Its null-accounting loop no longer advances the column index twice.
- `OrcGroup::EnsureReadList` builds a compact list containing the slot action, relation attribute index, column pointer, cached null bitmap, running null count, and optional fixed-width buffer.
- Projected missing attributes use a single-attribute bound. All-column reads fill the missing suffix once per row; dropped attributes remain null; null columns and non-null columns are read in separate loops.
- A fixed buffer is accepted only for a compatible `PaxCommColumn<T>`, the matching tuple descriptor type and type length, no nulls, and a byte count exactly equal to `GetNonNullRows() * sizeof(T)`.
- `OrcVecGroup::ReadTuple` uses the same binding and direct-buffer specialization. Its visibility loop is bounded and its nullable reads continue to use inline row positions.
- `GetTuple` random-access behavior and its null shuffle are unchanged.

The replay fixtures decode to `OrcGroup`, not `OrcVecGroup`. The `OrcVecGroup` implementation was updated for the actual vector-column storage path, but these fixtures measure the base implementation.

## Replay performance

Each sample uses `REPEATS=100`. Every timed pass opens and decodes a fresh group outside the measured interval; the interval contains only calls to `ReadTuple` and the returned-row counter. Values below are median `scan_ns_per_row`, with minimum–maximum across seven samples. The captures predate the follow-up missing-attribute bound correction. These fixtures have no missing attributes; that correction is covered by the default-column regression tests and a fresh six-case correctness run rather than a new timing claim.

| Case | Baseline | Final | Median reduction |
| --- | ---: | ---: | ---: |
| `hits-narrow` | 5.47 (5.11–6.24) | 4.43 (4.26–4.88) | 19.0% |
| `hits-wide` | 7.85 (7.29–8.59) | 7.72 (7.38–8.09) | 1.7% |
| `mixed-wide` | 12.17 (7.33–14.94) | 8.33 (7.60–9.97) | 31.6% |
| `mixed-deletes` | 14.15 (12.57–15.62) | 9.49 (8.88–10.93) | 32.9% |

The wide case is flat within its observed variance. The mixed baseline is especially variable, so its percentage should be read together with the intermediate steps in `replay-summary.csv`, not as a precise isolated effect.

`mixed-long-deletes` was added after the original baseline. Its final median is 18.59 ns per returned row (15.05–27.14). This denominator excludes 7,977 hidden rows, so this value is not comparable to the no-delete per-visible-row cost without accounting for visibility traversal. `mixed-all-deletes` returns zero rows and has no per-row timing.

The complete raw samples are `baseline.txt`, `step2.txt` through `step7.txt`, `step7-repeat.txt`, and `final.txt`. `replay-summary.csv` contains the medians and ranges. The accepted final correctness output is `final-correctness.txt`.

### Fixed-width selection

Temporary instrumentation confirmed that `hits-narrow` selects the `int16` direct-buffer branch. The final SF10 SQL profile contains no `PaxCommColumn<int>::GetDatum` samples, whereas Phase 0 attributed 3.82% of P-core cycles to that leaf. SF10 `count(*)` projects the non-null integer `l_partkey` anchor and returns the exact 59,986,052 result, providing the `int4` coverage requested by the plan.

The direct path therefore removes the virtual datum call in both measured cases. The sequential replay timings do not isolate a statistically reliable fixed-path-only latency gain; code layout and run-to-run variation remain visible between otherwise equivalent accepted builds.

### Rejected deleted-run range counting

A candidate replaced per-invisible-row null checks with `GetRangeNonNullRows` for each nullable projected column and cached the group row count. It passed all six correctness cases, including the long-run and invisible-only additions.

It did not improve the target case: `mixed-deletes` had a 10.58 ns/row median in `step7`, versus 10.37 in `step6` and 9.49 in the accepted final run. The same candidate also slowed the no-delete cases. Range counting was removed rather than retained on a correctness-only argument. `step7.txt` and `step7-repeat.txt` retain the rejected candidate's raw data.

## Perf evidence and flamegraphs

The replay captures use user-space cycles at 199 Hz with 8 KiB DWARF call graphs. They attach to the coordinator backend that directly invokes the replay function. Each capture performs a correctness pass and 10,000 timed replay passes. The profile covers the whole backend interval, including fresh group decode outside the replay's internal scan timer.

- [Narrow replay flamegraph](perf/hits-narrow-final.svg), [raw perf data](perf/hits-narrow-final.perf.data), and [symbol report](perf/hits-narrow-final.perf-report.txt): 857 P-core samples; `OrcGroup::ReadTuple` accounts for 67.47%, including 12.59% in one-time-per-group `EnsureReadList`. No `PaxCommColumn<short>::GetDatum` leaf remains.
- [Delete replay flamegraph](perf/mixed-deletes-final.svg), [raw perf data](perf/mixed-deletes-final.perf.data), and [symbol report](perf/mixed-deletes-final.perf-report.txt): 325 P-core samples; `ReadTuple` accounts for 49.92%, `PaxCommColumn<short>::GetDatum` for 10.15%, and the nullable `int64` datum call for 2.19%. The [instruction annotation](perf/mixed-deletes-final.read-tuple-annotate.txt) guided the rejected range-counting experiment.

The SQL capture uses the Phase 0 harness against the final Phase 1 build, with `optimizer=off`, `vec_exec.mode=off`, and five counts for each of `perf stat` and `perf record` on content 0.

- [Final SF10 SQL flamegraph](perf/lineitem-sf10-sql-final.svg), [raw perf data](perf/lineitem-sf10-sql-final.perf.data), and [symbol report](perf/lineitem-sf10-sql-final.perf-report.txt).
- The final report has 878 P-core and 19 E-core samples with no lost samples. The flamegraph and category comparison use P-core stacks; the raw data retains both core classes.
- The raw counters are in `perf/lineitem-sf10-sql-final.perf-stat.csv`. Their different enablement intervals are retained; no combined hybrid-CPU IPC or miss ratio is calculated.

Using the Phase 0 stack categorization for both SQL captures:

| SF10 P-core category | Phase 0 | Final row reader |
| --- | ---: | ---: |
| Storage row glue | 44.09% | 36.19% |
| `OrcGroup::ReadTuple` leaf | 15.31% | 10.72% |
| `PaxCommColumn<int>::GetDatum` leaf | 3.82% | 0.00% |
| Stock executor and aggregate | 50.24% | 57.43% |
| Decompression | 4.83% | 5.67% |

These are profile shares from different capture lengths: 20 Phase 0 queries versus five final queries. They show where CPU went in each run, not an eight-percentage-point guaranteed latency reduction. `sql-profile-summary.csv` and `sql-profile-leaves.csv` contain the categorized cycles and percentages.

## End-to-end SQL result

Seven same-session counts were run for each table with the Postgres planner and `vec_exec.mode=off`. The first run was discarded; the table reports the median and minimum–maximum of runs 2–7. Previous values come from the Phase 1 pre-ORC-optimization timing set with the same planner and mode.

| Query | Previous median | Final median (range) | Result |
| --- | ---: | ---: | --- |
| ClickBench `hits_pax` | 30.14 ms | 29.33 ms (20.46–29.91) | 1,000,000 |
| SF10 `lineitem_sf10_pax` | 1003.80 ms | 1010.24 ms (988.20–1025.63) | 59,986,052 |

Both are flat within the established run-to-run range. The row-reader optimization reduces local work without changing the dominant stock executor cost. Raw output is `end-to-end.txt`; the summary is `end-to-end-summary.csv`.

## Validation

- Final PAX build and install: `build.log`.
- All six replay digests: `final-correctness.txt` and `expected.txt`.
- Vector regression schedule: `pax-vec-test.log`, all three tests pass.
- Existing PAX schedule: `pax-existing-test.log`, 31/34 pass. Only the known three environment-sensitive cases fail; default values, dropped columns, updates, deletes, and visibility tests pass.
- SQL exact counts and timings: `end-to-end.txt` and the perf query logs.

The worktree was based on commit `e149a986055a8a5333f5907a59b58d24f9479cbd` plus the Phase 1 changes. The perf session JSON files record that base revision; the source files and this report describe the uncommitted worktree state used for the captures.
