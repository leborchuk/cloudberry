# Velox experiment: findings and requirements for a real executor

## Executive conclusion

The experiment answered a narrow question: can Velox replace the existing hand-written ungrouped aggregate kernel while consuming the same PAX Arrow batches and preserving Cloudberry's partial aggregate states? The implementation is correct for the supported subset, but it is slower overall. In the recorded run, eight actual Velox cases have a geometric-mean native/Velox ratio of **0.88x**, so Velox takes **1.14x** native time. There is no basis for making Velox the default kernel.

This is a negative result for the current adapter, not proof that Velox is unsuitable for every executor. It shows that moving only aggregate accumulation to a generic engine adds overhead without removing enough work elsewhere. A useful Velox executor must replace a complete vectorized region, retain Velox vectors throughout that region, and eliminate the current conversion and abstraction boundaries.

## What was implemented

The branch contains an optional engine selected with `vec_exec.engine=velox` and built with `USE_VELOX=ON`. Native remains the default.

The execution path is:

```text
PAX SeqScan
  -> existing Arrow C batches
  -> Arrow-to-Velox RowVector import for every batch
  -> Velox aggregate accumulators
  -> Velox intermediate vectors
  -> Cloudberry partial-state Datums
  -> existing stock final aggregate
```

Supported operations are ungrouped direct `count`, small-integer `sum`, and numeric/date `min`/`max`, with an optional existing vector-filter selection. Text and date counts are supported. Unsupported operations use the native aggregate as a whole; shapes outside the Phase 6 eligibility rule retain the stock plan. The implementation adds no plan nodes or intermediate execution stages.

Correctness checks include filtered input, nulls, negative values, dates, text, empty selections, and native fallback. `EXPLAIN ANALYZE` records the actual engine. All 11 output comparisons and all engine/plan assertions pass. Raw samples and plans are in `timings.csv`, `results.json`, and `plans.txt`.

## Measured result

The protocol uses the same one-million-row PAX table, three local segments, Odyssey session pooling, and the Postgres planner. Each engine runs five times; hot is the minimum of runs two through five. Engine objects are created on every execution. Process-wide function registration is warm from the preceding correctness checks, so the result does not blame first-process initialization.

| Case | Native hot (ms) | Velox hot (ms) | Native/Velox |
| --- | ---: | ---: | ---: |
| count-star | 3.570 | 3.278 | 1.09x |
| filtered count/sum | 4.521 | 4.534 | 1.00x |
| count/sum | 2.100 | 2.634 | 0.80x |
| text count | 4.571 | 6.492 | 0.70x |
| date min/max | 2.903 | 3.181 | 0.91x |
| bigint min/max | 2.998 | 3.705 | 0.81x |
| mixed types | 0.390 | 0.481 | 0.81x |
| empty hits | 4.888 | 4.992 | 0.98x |

The average-fallback and small-table stock-plan cases also produce the expected outputs and plans. They are excluded from the engine geometric mean.

## Why this implementation is slower

The following causes are established by comparing the implementation paths. No Phase 7 CPU flamegraph was captured, so their individual percentage contributions are not assigned.

### Arrow schema and vector import happens per batch

The native engine reads values directly from `ArrowArray` buffers. The Velox adapter calls `importFromArrowAsViewer` for every batch, reconstructing the Velox type/vector wrapper before any aggregate runs. Even when the underlying buffers are shared, wrapper and schema work remains. The engine therefore adds a conversion layer instead of eliminating one.

### Generic aggregate machinery exceeds the work required by simple kernels

Native count/sum/min/max updates small C++ states directly. The adapter creates a memory pool, `HashStringAllocator`, aggregate objects, group storage, argument vectors, and intermediate vectors for each engine instance. It then uses Velox's general accumulator interface and virtual calls. Those facilities are valuable for complex execution, but there is little work for them to amortize in these tiny ungrouped aggregates.

### The rest of the pipeline remains unchanged

PAX decoding, the existing filter, stock motion/final aggregation, and slot boundaries still run. Replacing only the accumulator cannot remove those costs. A generic engine can win when it also eliminates row-wise expression evaluation, grouping, sorting, and format transitions, but this experiment deliberately did not add those stages.

### Coverage is intentionally small

Average is excluded because Velox's integer intermediate state uses a floating-point sum while Cloudberry requires an exact integer partial state. Wide-integer sum, grouped/distinct aggregation, expressions, text min/max, and other types also fall back. The experiment cannot amortize engine setup across a large general-purpose executor because it only replaces a small subset.

### Startup and measurement qualifications

The current measurements include per-query engine construction but not first-process function registration. Timing variation between short queries is visible, so the conclusion is based on the geometric mean and consistent direction across most cases, not on count-star alone. No claim is made about Velox grouped aggregation, parallelism, or a full Velox pipeline.

## What must change for a real Velox executor

### 1. Replace complete compatible regions

Translate a supported Cloudberry plan region into Velox `PlanNode`s and run that region through Velox operators. Scan, filter, projection, aggregate, and eventually grouped/top-k processing should stay inside one Velox pipeline. The region must replace existing nodes directly; no extra local aggregation, deduplication, Motion, or format-conversion stage should be introduced.

Velox has no SQL parser or optimizer. Cloudberry must retain planning and provide a plan-fragment translator. Axiom can serve as an API reference, but its full CLI is not the integration path for PAX.

### 2. Keep vectors in Velox form

The central performance change is to eliminate per-batch schema/vector reconstruction. A PAX Velox source should produce `RowVector` directly, or transfer Arrow buffer ownership once and retain the resulting vectors through the region. Results should cross back to PostgreSQL only at the existing required slot/partial-state boundary. If a region must repeatedly alternate between native and Velox operators, it should remain native.

### 3. Cache immutable execution state

Function registration, type construction, aggregate specifications, and other immutable setup should be created once per backend/worker and reused across queries. Per-query engine construction should retain only the mutable accumulators. This reduces fixed cost, although it does not remove per-batch conversion by itself.

### 4. Implement PostgreSQL semantics explicitly

A production region needs exact partial/final states for integer average and wide sum, defined overflow behavior, numeric/date/timestamp handling, `bpchar` padding semantics, collation-aware strings, NULL behavior, grouped/distinct aggregation, and bounded spilling under `work_mem`. Unsupported shapes must fall back before plan replacement.

### 5. Integrate resource and error management

Velox memory pools need a deliberate relationship with PostgreSQL memory contexts and `work_mem`. Cancellation, PostgreSQL error conversion, spill accounting, and single-thread-per-segment execution need defined ownership. Velox worker threads should not be enabled implicitly inside each segment without a separate parallelism experiment.

### 6. Expand only after profiling

Capture perf data for the current adapter and then for a persistent-vector prototype. Confirm the cost of Arrow import, aggregate setup, and vector materialization before undertaking grouped execution. A reasonable next milestone is one filtered ungrouped aggregate with no per-batch schema import, followed by the same correctness matrix and a five-run comparison.

## Adoption gate

Velox should replace native execution only after it demonstrates all of the following:

1. Byte-identical results and stock partial-state compatibility over the existing fuzz and correctness suites.
2. No new plan stages and stock execution for every unsupported shape.
3. A complete 43-query run with no total-time regression and no material worst-query regression.
4. A repeatable geometric-mean win on the supported workload, large enough to justify the dependency and maintenance cost.
5. A documented memory, cancellation, spilling, and packaging model.

The current experiment meets the correctness and narrow-plan requirements, but fails the performance and dependency-value requirements. Native remains the appropriate default on `clickbench-improve`.

## External context

The [published DataFusion and Velox references](../references/RESULTS.md) provide the same-machine comparison. DataFusion is faster than Velox/Axiom on all 43 queries in the recorded c8g result. Those results use the full Parquet dataset and different integration paths, so they guide expectations but do not explain the local PAX timings by themselves.
