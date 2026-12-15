# Full-scale ClickBench on 64 CPUs

This directory prepares and measures the complete **99,999,493-row** ClickBench dataset with the current PAX vector executor. It uses eight primary segments, `work_mem=1GB` per operation per segment, min/max statistics, the official Cloudberry B-tree, q25-q27 covering/partial indexes, and Odyssey session pooling.

Recommended test host: 64 CPUs, 256 GiB RAM, and at least 250 GiB free disk. The TSV, PAX table, indexes, build tree, and perf captures are large. Keep other CPU-intensive workloads off the machine during measurement.

## 1. Transfer and dependencies

Clone the repository at the full-scale commit and change to its root. Install the Cloudberry build prerequisites from `gpAux/BUILD_INSTRUCTIONS`, plus Odyssey prerequisites: CMake, a C/C++ compiler, OpenSSL, Flex, Bison, and PAM development headers. `git`, `curl`, `pkg-config`, Python 3, Perl, and Linux `perf` are also required.

The setup script builds Apache Arrow/Parquet **20.0.0** locally if pkg-config cannot find them. It also builds Cloudberry and Odyssey without root privileges. All generated files default to `/tmp/cb-fullscale`; set `FULLSCALE_WORK` to use another filesystem.

```bash
export FULLSCALE_WORK=/tmp/cb-fullscale
./plans/vectorized-pax/phase9/full-scale/setup.sh
```

Setup performs these steps once and reuses them on later invocations:

1. Builds Arrow, Cloudberry with `--enable-orca --enable-pax --enable-vec-exec`, and Odyssey.
2. Creates a demo cluster with eight primaries, no mirrors or standby, coordinator port `15350`, and database `clickbench`.
3. Downloads the official [hits.tsv.gz](https://datasets.clickhouse.com/hits_compatible/hits.tsv.gz), creates `hits_pax` from [schema.sql](schema.sql), and loads it.
4. Creates [indexes.sql](indexes.sql), analyzes the table, and verifies exactly 99,999,493 rows.
5. Starts Odyssey on `127.0.0.1:16432` and clones the FlameGraph scripts.
6. Writes connection and pool verification to `results/setup-connections.txt`.

The schema follows the [official Cloudberry ClickBench definition](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/create.sql) with PAX min/max columns. If a previous load is incomplete, setup stops with the actual row count; repair or remove that table manually before retrying.

Useful overrides:

```bash
export SEGMENTS=8
export BUILD_JOBS=64
export PORT_BASE=15350
export ODYSSEY_PORT=16432
export DATA_FILE=$FULLSCALE_WORK/data/hits.tsv.gz
```

## 2. Measure all queries

Run the timing suite before collecting profiles:

```bash
./plans/vectorized-pax/phase9/full-scale/run-benchmark.sh
```

The runner executes all 43 queries with both planners and vectorization off/on. Each configuration has one initial execution and three timed executions in the same client session. Hot time is the minimum of runs two and three. The suite also compares stock/vector outputs and runs 16 deterministic tie-breaker checks.

Artifacts default to `/tmp/cb-fullscale/results/timings`:

- `RESULTS.md`: per-query stock/vector table and geometric means.
- `timings.csv`: all 516 timing samples.
- `summary.csv`: first and hot times for all 172 configurations.
- `results.json`: query outputs and exact-match status.
- `deterministic-results.json`: 16 full-order correctness checks.
- `plans.txt`: 172 planner-only execution plans.
- `environment.txt`: revision, host, build, settings, indexes, and storage metadata.
- `SHA256SUMS`: artifact integrity hashes.

For another run, preserve the previous directory and choose a new one:

```bash
RESULTS_DIR=$FULLSCALE_WORK/results/timings-run2 \
  ./plans/vectorized-pax/phase9/full-scale/run-benchmark.sh
```

`WORK_MEM_KB` defaults to `1048576` and can be overridden explicitly.

## 3. Collect analyzed plans and perf data

Allow perf for the current user and verify it before starting:

```bash
sudo sysctl kernel.perf_event_paranoid=1
perf stat -e task-clock,cycles,instructions -- true
```

Then run the second-pass collector:

```bash
./plans/vectorized-pax/phase9/full-scale/collect-profiles.sh
```

This is separate from timing. It first executes every query once per planner/vector mode with `EXPLAIN (ANALYZE, BUFFERS, TIMING OFF, SUMMARY ON)`, then profiles q29 with vectorization off and on under the Postgres planner. Profiling captures the content-0 reader: `perf stat`, `perf record` at 199 Hz with DWARF call graphs, decoded `perf script`, symbol report, folded stacks, and an SVG flamegraph. The query log and session metadata identify the exact SQL and backend PID.

Artifacts default to `/tmp/cb-fullscale/results/profiles`:

- `plans/plan-times.csv`: planning and execution times for all 172 configurations.
- `plans/plans.txt`: combined analyzed plans.
- `plans/qNN-planner-*-vector-*.txt`: one analyzed plan per configuration.
- `perf/*.perf-stat.csv`: raw hardware or software counters.
- `perf/*.perf.data`: raw perf samples.
- `perf/*.perf.txt`: decoded samples.
- `perf/*.perf-report.txt`: symbol summaries.
- `perf/*.folded`: folded call stacks.
- `perf/*.svg`: flamegraphs.
- `perf/*.query.log` and `.session.json`: SQL, timing output, and capture protocol.
- `SHA256SUMS`: recursive artifact hashes.

Select analyzed plans or additional perf captures with environment variables. Names are comma-separated for plans and space-separated for profiles:

```bash
PLAN_QUERIES=q05,q17,q19,q29,q34,q40 \
PROFILE_QUERIES='q05 q17 q19 q24 q29 q34 q40' \
PROFILE_PLANNERS='off on' \
PROFILE_MODES='off on' \
PROFILE_REPEATS=1 \
RESULTS_DIR=$FULLSCALE_WORK/results/profiles-focused \
  ./plans/vectorized-pax/phase9/full-scale/collect-profiles.sh
```

Use `PROFILE_REPEATS` to lengthen short-query captures. Perf `data` and decoded stack files can become large when profiling long queries repeatedly.
