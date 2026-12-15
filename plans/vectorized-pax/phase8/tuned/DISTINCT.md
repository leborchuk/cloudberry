# Generalized exact distinct aggregation

## Implementation

Direct ungrouped `COUNT(DISTINCT value)` is now eligible for the existing vectorized partial aggregate over a PAX scan. `VecSupportedAggregate` in `contrib/pax_storage/src/cpp/access/vec_exec.cc` accepts distinct counts only when the existing expression/type checks pass. Grouped distinct, unsupported collations/types, and plans with `TupleSplit` remain stock. In particular, multiple distinct aggregates in one plan currently produce `TupleSplit` and are not forced through this path.

The implementation in `gpcontrib/arrow_kit/format/vec_kernel.cc` replaces the existing partial aggregate; it adds no local deduplication, Motion, or other plan stage:

1. A hash set removes duplicate non-null values during Arrow-batch input.
2. When the per-aggregate budget is exceeded, the set is sorted into a deterministic order and written to a temporary run file.
3. Sorted runs are merged at most 16 at a time until one run remains. Each merge streams values and releases/nulls file pointers immediately after close.
4. A final streaming pass counts unique values and emits the same stock partial count consumed by the existing final aggregate.

The sort order is only for deduplication, not SQL ordering, so it does not change comparison semantics. `NaN` and signed-zero normalization follow the existing vector value representation. Multiple distinct aggregates divide the hash-state budget when they are independently supported, and final merge work is streamed. The hash-state accounting tracks values and their capacities; temporary-file buffers are managed by the existing workfile machinery.

## Correctness verification

- Existing vector regression schedule: **4/4 tests pass**.
- Generalized coverage includes int2/int4/int8, float4/float8, text with supported collation, date/timestamp, NULL-only columns, expressions, filters, `NaN`, and signed zero.
- The 64 kB tests force sorted-run spilling and return exact results.
- Randomized PAX/Parquet fuzzing: **120 query shapes plus Parquet comparisons pass**.
- Existing PAX suite: **31/34**, with only the previously known `cbdb_parallel`, `cluster`, and `db_size_functions` environment-sensitive failures.
- Full ClickBench: all 43 queries succeed under both planners and both vector settings, with exact non-tied outputs and all deterministic tie-breaker checks.

## Focused q05/q06 measurements

Protocol: Postgres planner, Odyssey session pooling, five executions, minimum of runs two through five. All stock/vector outputs match exactly.

| Query | work_mem | Stock hot (ms) | Vector hot (ms) | Speedup |
| --- | ---: | ---: | ---: | ---: |
| q05 `COUNT(DISTINCT UserID)` | default | 101.608 | 6.215 | **16.35x** |
| q05 `COUNT(DISTINCT UserID)` | 64 kB | 143.675 | 12.809 | **11.22x** |
| q06 `COUNT(DISTINCT SearchPhrase)` | default | 58.132 | 57.041 | 1.02x |
| q06 `COUNT(DISTINCT SearchPhrase)` | 64 kB | 62.148 | 61.197 | 1.02x |

Q06 stays stock in the full suite because exact distinct on `SearchPhrase` requires a redistribution plan rather than a direct partial aggregate over the scan. Its deterministic collation is eligible; the plan shape is the limitation. It is a fallback/parity check, not evidence of a vector text gain. Q05 shows the intended high-cardinality improvement.

With `work_mem=1GB` per operation per segment, the full-suite direct-stock q05 time is 141.971 ms and the best vector time is **7.264 ms**, a **19.55x** local improvement. Raw focused results are in `DISTINCT-BENCHMARK.md`, `distinct-benchmark-timings.csv`, and `distinct-benchmark-outputs.json`.

## DataFusion and target comparison

The updated projection divides the published full-scale Cloudberry q05 time by the measured full-suite speedup:

- Projected Cloudberry q05 with 1GB `work_mem`: **0.111 s**.
- Published DataFusion q05: **0.099 s**. Cloudberry is projected **1.12x slower**, rather than 21.85x slower before this work.
- Needed time for 2x ClickHouse: **0.114 s**. The target is reached.

The original published Cloudberry result required **18.97x** improvement to reach that target. The current report has **5/43** queries within the target. Overall hot geometric mean improves from **18.03x to 11.31x**, and the Combined projection from **13.06x to 8.97x**. These are scenario projections, not a full-scale rerun. Other operators have mixed timing changes, so the larger budget is not claimed as a suite-wide improvement.

## `work_mem` and workfile limits

Cloudberry has all of these controls, and the new executor uses the normal `BufFileCreateTemp` workfile registration path:

| Control | Scope and behavior | New executor behavior |
| --- | --- | --- |
| `work_mem` | Hash/allocation budget supplied to the vector engine | Divided across independently supported distinct states. Spilling starts when the estimated distinct-set size exceeds its share. |
| `gp_workfile_limit_files_per_query` | Per-segment query workfile-count limit; zero disables it | Enforced by the workfile manager when a new sorted run is created. |
| `gp_workfile_limit_per_query` | Per-segment query spill-space limit in KB; zero disables it | Enforced as sorted-run bytes are written. |
| `gp_workfile_limit_per_segment` | Postmaster-wide per-segment spill-space limit in KB | Applies to the same registered files. |
| `gp_workfile_max_entries` | Postmaster-wide number of concurrent workfile sets, default 8192 | Applies to every run and merge output. |

The forced-limit tests in `distinct-workfile-limits.log` verify the query-level behavior:

- `gp_workfile_limit_files_per_query=1` fails with `number of workfiles per query limit exceeded`.
- `gp_workfile_limit_per_query=1` fails with `workfile per query size limit exceeded`.
- The same 64 kB query succeeds without those limits and returns 79,842.

`work_mem` is an approximate **distinct-state budget**, not a hard cap on the entire backend. Accounting covers `Value` objects, string capacities, and hash-node overhead, but not every `unordered_set` bucket, Arrow batch, PAX allocation, or workfile buffer. Therefore a 64 kB test proves spilling, not that the whole executor uses less than 64 kB.

The 16-way merge bounds merge inputs to 16 files plus one output per distinct state. The original sorted runs accumulate until finalization, so the per-query file-count and entry limits can still be exceeded; the executor reports the workfile error rather than bypassing it. File pointers are released and nulled after each close, and remaining resources use the normal query/workfile cleanup path.

## Remaining limitations

- Grouped distinct and multi-distinct `TupleSplit` plans remain stock.
- Text support inherits the existing collation restrictions; ineligible collations remain stock.
- No approximate distinct algorithm is used, so results remain exact under high cardinality and spilling.
- Further work should profile string-heavy distinct cases and investigate plan shapes that can support multiple distinct aggregates without adding stages.

See [RESULTS.md](RESULTS.md) for the current per-query report and `distinct/` for full-suite raw artifacts.
