# Generalized vector arithmetic for aggregate inputs

## Implementation

`VecCompileExpression` in `contrib/pax_storage/src/cpp/access/vec_exec.cc` now recognizes `OpExpr` for `+`, `-`, and `*` with one column and one integer constant. `gpcontrib/arrow_kit/format/vec_kernel.cc` evaluates the operation directly over Arrow batches for `int2`, `int4`, and `int8`, including null propagation and selection handling.

Arithmetic is fused into the existing `VecAgg`; there is no separate projection node or new execution stage. Existing sum, average, min/max, count, and other expression consumers share the same evaluator. Distinct expressions whose plan requires redistribution remain stock.

The evaluator uses signed overflow builtins and then checks the PostgreSQL result width:

- `int2` result: `smallint out of range`;
- `int4` result: `integer out of range`;
- `int8` result: `bigint out of range`.

Aggregate accumulation retains the existing int64 or int128 state where required. It does not silently turn every operation into an unchecked wide-integer calculation. Constants wrapped in `RelabelType` are supported, as is subtraction with the constant on the left.

Current scope is integer column/constant `+`, `-`, and `*`. Division, floating-point arithmetic, and column-column arithmetic remain stock for later generalized work.

## Correctness verification

- All four vector regression tests pass.
- Coverage includes type promotion, nulls, negative constants, constant-left subtraction, distinct redistribution fallback, and `smallint`/`integer`/`bigint` overflow messages.
- Randomized correctness: **120 PAX shapes plus Parquet comparisons pass**.
- Full ClickBench: all 43 queries produce correct outputs under both planners and vector settings, with 516 samples.

## Q30 result

Q30 evaluates 90 sums over `ResolutionWidth` and constants 0 through 89. Before arithmetic support, it used a stock `SeqScan -> Partial Aggregate` plan and took about 268 ms in the captured Postgres run. The new plan has one `VecAgg` containing all 90 sums and completes in **60.858 ms** in the captured plan. `q30-explain.txt` preserves the old plan and `q30-vector-explain.txt` contains the new one.

Focused five-run benchmark with 1GB `work_mem`:

| Stock hot | Vector hot | Speedup |
| ---: | ---: | ---: |
| 224.916 ms | 61.018 ms | **3.69x** |

The full suite gives **62.472 ms** with the Postgres planner and 82.587 ms with ORCA. Stock and vector outputs match exactly. Raw samples are in `arithmetic-benchmark-timings.csv` and `ARITHMETIC-BENCHMARK.md`.

## Full-scale projection and remaining work

The updated full-scale q30 projection is about **1.82 s**, compared with **0.060 s** for DataFusion and the **0.138 s** 2× ClickHouse target. The original published Cloudberry result needed **50.96x** improvement; the current projection still needs about **13.18x**. The arithmetic change is a useful constant-factor improvement, but q30 remains far from the target.

Overall:

- Queries within the 2× target: **5/43**.
- Hot geometric-mean ratio: **18.03x to 11.31x**.
- Combined ratio: **13.06x to 8.97x**.

The remaining operations are still real arithmetic work: all 90 sums must be evaluated. Further gains need more efficient shared expression evaluation, broader type/operator coverage, and reduced per-row overhead without introducing extra plan stages. See [RESULTS.md](RESULTS.md) for the full per-query report and `arithmetic/` for raw artifacts.
