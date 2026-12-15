# Reproducing the combined tuned ClickBench run

## Work goal and principles

Our goal is a modern vectorized execution engine for PAX, targeting no more than 2x ClickHouse hot execution time on ClickBench. We use the queries as measurements of generalized execution techniques, not as instructions for query-specific special cases.

- Enable the vector executor for every supported operation when vectorization is enabled; do not add profitability exceptions that silently return supported work to the row executor.
- Replace existing SeqScan, filter, aggregation, and ordered-scan nodes with vectorized or index-only equivalents. Do not introduce additional Motion, projection, deduplication, aggregation, or other intermediate stages to make a plan vectorized.
- Keep implementations general across queries and data types. Tune the executor and storage primitives rather than individual ClickBench queries.
- Treat query optimization and new operator classes as separate work. Current execution work focuses on sequential scans, filtering, aggregation, and index-only replacements; joins and other operators follow later.
- Preserve exact correctness, stock aggregate-state compatibility, memory limits, spilling behavior, and planner semantics while improving performance.

This experiment combines the current native vector executor with exact, memory-bounded distinct aggregation, Odyssey session pooling, and focused PAX min/max statistics. It does not use Bloom filters or Velox.

Start Cloudberry and Odyssey using [../../phase7/odyssey/README.md](../../phase7/odyssey/README.md). Then run from the repository root:

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PGDATABASE=phase1

PGPORT=15350 psql -X -v ON_ERROR_STOP=1 \
  -f plans/vectorized-pax/phase8/tuned/setup.sql

unset PGHOST
export PGPORT=15350
python3 plans/vectorized-pax/phase6/clickbench/run.py \
  --table hits_pax --sparse-filter on \
  --output plans/vectorized-pax/phase8/tuned/direct
python3 plans/vectorized-pax/phase6/clickbench/validate_ties.py \
  --table hits_pax --output plans/vectorized-pax/phase8/tuned/direct

export PGHOST=127.0.0.1 PGPORT=16432
python3 plans/vectorized-pax/phase6/clickbench/run.py \
  --table hits_pax_tuned --sparse-filter on \
  --work-mem-kb 1048576 --output plans/vectorized-pax/phase8/tuned/grouped
python3 plans/vectorized-pax/phase6/clickbench/validate_ties.py \
  --table hits_pax_tuned --output plans/vectorized-pax/phase8/tuned/grouped
python3 plans/vectorized-pax/phase8/tuned/analyze.py
```

The focused table has min/max on `AdvEngineID`, `UserID`, `EventDate`, `CounterID`, `IsRefresh`, `DontCountHits`, `IsLink`, `IsDownload`, `TraficSourceID`, `RefererHash`, and `URLHash`. It uses the original compression and `UserID` distribution. Its local storage is 94,253,617 bytes versus 94,249,657 for the original table.

[RESULTS.md](RESULTS.md) reports local tuned time, projected full-dataset time, the 2x ClickHouse target, and additional speedup needed for every query. `per-query.csv` contains the complete numeric comparison, and `summary.json` contains the aggregate projection. [INDEXES.md](INDEXES.md) documents the q25-q27 implementation and index applicability for all 43 queries.

[ARITHMETIC.md](ARITHMETIC.md) describes overflow-checked vector arithmetic and the q30 improvement. [DISTINCT.md](DISTINCT.md) describes the generalized exact distinct implementation, sorted-run spill algorithm, correctness coverage, and focused q05/q06 results. Run the focused benchmarks with:

```bash
python3 plans/vectorized-pax/phase8/tuned/distinct_benchmark.py
python3 plans/vectorized-pax/phase8/tuned/arithmetic_benchmark.py
```

Aggregate-shape regression coverage is in `contrib/pax_storage/sql/vec_agg_shapes.sql`. It exercises mixed grouped distinct aggregation, single-stage and streaming aggregates, computed minute keys, and vector scan/filter below existing Motion nodes. The ClickBench correctness suite uses 16 deterministic tie-breaker checks.
