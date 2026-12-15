# Phase 0–6 review and performance regression

Vectorization increases total hot query time on the one-million-row ClickBench subset by **37.8% with the Postgres planner** and **32.3% with ORCA**. It slows 26 of 43 queries with Postgres and 27 with ORCA. The geometric mean improves by 1.18× and 1.11× respectively because several short queries become much faster. All 516 raw timings reconcile with the saved summaries. [Full-suite results](clickbench/RESULTS.md)

Independent recheck medians, in milliseconds, alternating execution modes:

| Query | Postgres stock → vector | ORCA stock → vector |
| --- | ---: | ---: |
| q24, wide filtered top-k | 300 → 777 | 316 → 782 |
| q33, high-cardinality grouped aggregation | 415 → 902 | 497 → 992 |

## Correctness findings

1. **High — `char(n)` produces wrong results in the filter and expression kernels.** On a PAX table with `char(4) COLLATE "C"`, `WHERE c = 'x'` counted 15 rows in stock mode and zero in vector mode. A separate `min(length(c)), max(length(c))` query returned `1,3` stock and `4,4` vectorized. Phase 1 correctly preserved padding at the slot boundary. The newer operators then compare or count the padded bytes directly. Keep that representation at the slot boundary and implement PostgreSQL's type semantics in the kernels. Until then, refuse `bpchar` in the affected operators. Add coverage for equality, length, grouping, distinct, and ordering. [Filter comparison](../../../contrib/pax_storage/src/cpp/access/vec_filter.cc#L257) · [Length kernel](../../../gpcontrib/arrow_kit/format/vec_kernel.cc#L201)

2. **High — An error during spill merge can close an already freed `BufFile`.** `Finish()` closes files one at a time but leaves their pointers in `spill_files_` until the merge succeeds. If a later partition raises an error, query cleanup destroys the engine, whose destructor closes every pointer still in the vector. `BufFileClose` frees the object. Remove or null each entry as ownership is released, and exercise an error after at least one partition has closed. This is a source finding. [Spill merge and destructor](../../../gpcontrib/arrow_kit/format/vec_kernel.cc#L846) · [Query cleanup](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L88) · [BufFileClose](../../../src/backend/storage/file/buffile.c#L578)

3. **Medium — The Parquet test bridge accepts narrower integer buffers and reads them as `int64`.** The shared schema check accepts Arrow `int16` and `int32` for a PostgreSQL `int8` destination. The bridge passes the original buffer to a kernel configured for `INT8OID`, which reads eight bytes per element. That can read past the logical buffer and produce wrong results. Require Arrow `int64` at this entry point or normalize the input before calling the kernel. The current direct Parquet test does not establish that the wider schema contract is safe. [Schema check](../../../gpcontrib/arrow_kit/format/arrow_decode.c#L118) · [Parquet bridge](../../../contrib/datalake_fdw/src/test/vec_parquet_test.cpp#L102) · [Kernel reads](../../../gpcontrib/arrow_kit/format/vec_kernel.cc#L121)

## Performance recovery

1. **Stop rewriting eligible scans by default.** In q24, the LIKE predicate and top-N sort stay stock. The observable plan change is a VecScan that crosses the Arrow-to-slot boundary for a wide projection. q23 and q28 show the same scan-only pattern. Use stock PAX when no useful operator fuses into the region. For mixed VecFilter plus stock execution, require evidence that enough rows are removed to pay for conversion. q24 should fall back to stock until it can use the actual filter and late-materialized top-k path. [Scan rewrite](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L265) · [q24 plans](clickbench/plans.txt#L1190)

2. **Require meaningful local reduction before introducing grouped partial aggregation.** In q33, the sampled vector segment emits 337,015 rows from 337,015 inputs, widens Motion tuples from 16 to 40 bytes, and reads and writes about 58.6 MiB each in its own spill. Stock avoids that local aggregation stage. Gate the split on estimated local groups, input rows, partial-state width, and memory. When the gate rejects the rewrite, preserve stock aggregation and let the scan pass its own profitability check independently. [Aggregate matcher](../../../contrib/pax_storage/src/cpp/access/vec_exec.cc#L867) · [q33 plan and spill analysis](clickbench/q33-analysis.md)

3. **Fix memory bounds before broadening grouped and distinct execution.** The spill merge retains every finished group in `final_groups`, and direct distinct sets have no spill bound. At full ClickBench scale, the grouped path can still exceed its intended memory budget after spilling. Stream finalized partitions to the consumer, bound an individual skewed partition, and keep direct distinct on the stock path when the set is unlikely to fit. Then profile string key ownership and shared expression evaluation. The length benchmark already shows that recomputing one expression for three aggregates can erase the batch benefit. [Grouped spill implementation](../../../gpcontrib/arrow_kit/format/vec_kernel.cc#L846) · [Phase 6 measurements](REPORT.md)

Narrow eligibility in the next patch. Preserve the demonstrated wins for ungrouped aggregates and other proven fused shapes. q24 and q33 together explain about 50% of the Postgres penalty and 54% of the ORCA penalty. Even assigning both stock latency leaves roughly 1.08 s and 0.91 s of extra hot time respectively. Use the complete suite as the acceptance gate and track total hot time, geometric mean, and the largest per-query regressions together.

## Verification scope

The review covered the phase artifacts and the main executor, filter, aggregate, top-k, spill, and Parquet boundaries. OCR selected 59 files. The live checks were targeted. The review did not rerun every regression suite, rebuild, or change source. Saved logs report 4/4 vector regressions passing and 31/34 in the wider PAX suite. The official full-data Combined score and the parallelism workstream remain unverified. [Phase 6 verification](REPORT.md)
