# Phase 0 laptop `count(*)` baseline

Run date: 2026-12-10. Cloudberry revision: `f3056cb9666fc8d938b4f5c9c113499289f16adf` on branch `clickbench-improve`.

The optimized cluster, four-storage-format datasets, timing runs, plans, storage metadata, raw perf captures, and flamegraphs are complete. The initial perf failure is recorded in [perf-access.txt](perf-access.txt); it was resolved by setting `kernel.perf_event_paranoid=1` before the captures. The full analysis is in [REPORT.md](REPORT.md).

## Environment

- Build and source: `/tmp/cb-phase0/install` and `/tmp/cb-phase0/src`.
- Configure: `--enable-orca --enable-pax`, `CFLAGS/CXXFLAGS=-O2 -g -fno-omit-frame-pointer`; assertions disabled and PAX CMake Release mode.
- Cluster: port 15340, one coordinator, three primary segments, no mirrors or standby; UDP interconnect; `enable_parallel=off`.
- Host: 20 logical CPUs, 31 GiB RAM. Full details and settings: [environment.txt](environment.txt).
- TPC-H: SF10 `lineitem`, 59,986,052 rows, generated with Mingli Zhang's [`avamingli/pg_tpch`](https://github.com/avamingli/pg_tpch), revision `2735b06a601f7f9b81012342e258a1712b7a904b`.
- ClickBench: first 1,000,000 rows from `https://datasets.clickhouse.com/hits_compatible/hits.tsv.gz`; schema from the official Cloudberry ClickBench `create.sql`.
- Heap, AO row, AOCO, and PAX copies of each dataset. AO/AOCO/PAX use Zstandard level 1. Exact counts are in [counts.txt](counts.txt); sizes and load times are in [load.tsv](load.tsv).

The earlier preparation records are retained as `environment-20261209.txt`, `load-20261209.tsv`, and `perf-access-20261209.txt`.

## Setup protocol

The clean source was produced with `git archive HEAD`. PAX's `tabulate`, `googletest`, and `googlebench` sources were restored at the gitlink revisions recorded in HEAD. Configure and build:

```bash
cd /tmp/cb-phase0/src
./configure \
  --prefix=/tmp/cb-phase0/install \
  --enable-orca --enable-pax \
  CFLAGS='-O2 -g -fno-omit-frame-pointer' \
  CXXFLAGS='-O2 -g -fno-omit-frame-pointer'
make -j20 install
```

Create the cluster and database:

```bash
source /tmp/cb-phase0/install/cloudberry-env.sh
export PORT_BASE=15340 NUM_PRIMARY_MIRROR_PAIRS=3
export WITH_MIRRORS=false WITH_STANDBY=false
make -C /tmp/cb-phase0/src/gpAux/gpdemo create-demo-cluster
source /tmp/cb-phase0/src/gpAux/gpdemo/gpdemo-env.sh
createdb phase0
```

Generate SF10 with the extension:

```bash
source /tmp/cb-phase0/install/cloudberry-env.sh
git clone https://github.com/avamingli/pg_tpch.git /tmp/cb-phase0/pg_tpch
make -C /tmp/cb-phase0/pg_tpch install
source /tmp/cb-phase0/src/gpAux/gpdemo/gpdemo-env.sh
psql -XAt -d phase0 -v ON_ERROR_STOP=1
```

```sql
CREATE EXTENSION tpch;
SELECT tpch.config('data_dir', '/tmp/cb-phase0/input');
SELECT tpch.gen_data(10, 4);
```

The extension writes `chunk_1/lineitem.tbl.1` through `chunk_4/lineitem.tbl.4`. Concatenate them in numeric order as `/tmp/cb-phase0/input/lineitem-sf10.tbl`, then remove the trailing `|` from each dbgen row (`sed -i 's/|$//'`) before using the loader. Verify 59,986,052 lines. The unmodified generator chunks were retained during this run.

Build, cluster, generator, and load logs are stored beside this report as `configure.log`, `build.log`, `cluster-create.log`, `pg-tpch-*.log`, `tpch-generation.log`, `load.log`, and `load-hits.log`.

## Timing protocol

From the repository root:

```bash
source /tmp/cb-phase0/install/cloudberry-env.sh
source /tmp/cb-phase0/src/gpAux/gpdemo/gpdemo-env.sh
export PGDATABASE=phase0
python3 plans/vectorized-pax/phase0/laptop/benchmark.py load lineitem-sf10
python3 plans/vectorized-pax/phase0/laptop/benchmark.py load hits
python3 plans/vectorized-pax/phase0/laptop/benchmark.py measure hits lineitem-sf10
psql -XAt -d phase0 -v ON_ERROR_STOP=1 \
  -f plans/vectorized-pax/phase0/laptop/storage-metadata.sql \
  > plans/vectorized-pax/phase0/laptop/storage-metadata.txt
```

For each planner (`optimizer=off` for Postgres, `on` for ORCA), the harness:

1. Captures `EXPLAIN (ANALYZE, BUFFERS, TIMING OFF)` for every query.
2. Executes seven `SELECT count(*)` statements in one psql session.
3. Records every `Time:` value, discards the first, and computes median/min/max over six runs.
4. Measures `SELECT 1` and `SELECT count(*)` from an empty PAX table in fresh and reused sessions using the same protocol.

Artifacts:

- [timings.csv](timings.csv): every measured execution, including discarded first runs.
- [summary.csv](summary.csv): median/min/max summaries.
- [plans.txt](plans.txt): executed plans, planning times, execution times, and buffers.
- [storage-metadata.sql](storage-metadata.sql) and [storage-metadata.txt](storage-metadata.txt): codecs, sizes, anchor columns, and PAX micro-partition counts.
- [benchmark.py](benchmark.py): load and timing harness.

## Perf capture protocol

First make perf available to the current user:

```bash
sudo sysctl kernel.perf_event_paranoid=1
cat /proc/sys/kernel/perf_event_paranoid  # must print 1
perf stat -e task-clock,cycles,instructions -- true
```

Then capture PAX and AOCO separately from the repository root:

```bash
source /tmp/cb-phase0/install/cloudberry-env.sh
source /tmp/cb-phase0/src/gpAux/gpdemo/gpdemo-env.sh
export PGDATABASE=phase0
python3 plans/vectorized-pax/phase0/laptop/capture.py lineitem_sf10_pax
python3 plans/vectorized-pax/phase0/laptop/capture.py lineitem_sf10_aoco
python3 plans/vectorized-pax/phase0/laptop/capture.py hits_pax
python3 plans/vectorized-pax/phase0/laptop/capture.py hits_aoco
```

For each table, [capture.py](capture.py) opens one psql session, warms the target scan, records the Cloudberry session ID, identifies the content-0 reader, and captures 20 counts with `perf stat` followed by 20 counts with `perf record`. Sampling is user-only `cycles` at 199 Hz with DWARF call graphs (8 KiB stacks); `cpu-clock:u` and software counters are fallbacks when hardware events are unsupported. Sampling is separate from the timing harness.

Each capture produces:

- `TABLE-planner-off.perf.data`: raw perf events.
- `TABLE-planner-off.perf-stat.csv`: counter totals for the recorded reader and interval.
- `TABLE-planner-off.query.log`: warm-up and all 40 count results/timings.
- `TABLE-planner-off.session.json`: PID, session ID, revision, event, frequency, and protocol metadata.
- `TABLE-planner-off.perf.txt`: decoded `perf script` output.
- `TABLE-planner-off.perf-report.txt`: symbol report.
- `TABLE-planner-off.folded`: folded stacks.
- `TABLE-planner-off.svg`: flamegraph.
- `TABLE-planner-off.perf-record.log` and `.perf-preflight.txt`: capture diagnostics.

## Profile analysis and conclusions

[REPORT.md](REPORT.md) contains the timing comparison, flamegraph analysis, ranked CPU observations, and hypothesis verdicts. [analyze_profiles.py](analyze_profiles.py) derives [profile-summary.csv](profile-summary.csv), [profile-leaves.csv](profile-leaves.csv), and [capture-summary.csv](capture-summary.csv) from the captured artifacts.
