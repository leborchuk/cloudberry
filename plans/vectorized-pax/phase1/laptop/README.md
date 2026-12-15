# Phase 1 laptop benchmark protocol

The Phase 1 implementation is evaluated on the same host and datasets as Phase 0. The main analysis is in [REPORT.md](../REPORT.md).

## Environment

- Cloudberry working tree based on `e149a986055a8a5333f5907a59b58d24f9479cbd`, plus Phase 1 changes.
- Optimized build with `-O2 -g -fno-omit-frame-pointer`; assertions disabled and PAX Release mode.
- Configure options: `--enable-orca --enable-pax --enable-vec-exec`.
- Arrow and Parquet 20.0.0, built locally in `/tmp/cb-phase0/arrow`.
- Coordinator port 15350, three primary segments, no mirrors or standby.
- TPC-H SF10 `lineitem`: 59,986,052 rows. ClickBench `hits`: first 1,000,000 rows.
- Exact results: `counts.txt` and the regression schedule. [environment.txt](environment.txt) records host and server details.

## Build and cluster

```bash
export PKG_CONFIG_PATH=/tmp/cb-phase0/arrow/lib/pkgconfig
cd /tmp/cb-phase1/src
./configure \
  --prefix=/tmp/cb-phase1/install \
  --enable-orca --enable-pax --enable-vec-exec \
  CFLAGS='-O2 -g -fno-omit-frame-pointer' \
  CXXFLAGS='-O2 -g -fno-omit-frame-pointer'
make -j20 install

source /tmp/cb-phase1/install/cloudberry-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PORT_BASE=15350 NUM_PRIMARY_MIRROR_PAIRS=3
export WITH_MIRRORS=false WITH_STANDBY=false
make -C /tmp/cb-phase1/src/gpAux/gpdemo create-demo-cluster
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
createdb phase1
```

`configure` and Autoconf 2.69 are recorded in `configure.log` and `environment.txt`. `binary-sizes.txt` records the PAX and Arrow shared-library sizes.

## Regression

```bash
make -C /tmp/cb-phase1/src/contrib/pax_storage pax-vec-test
```

The schedule covers both planners, custom-region plans, scan-only projections, stock quals, empty input, nulls, deleted groups, missing-column defaults, temporal infinities, bpchar byte lengths, joins, generic parameters, dynamic partitions, and backend reuse after an error. See `pax-vec-test.log`.

The existing PAX suite log is `pax-existing-test.log`. Three environment-sensitive cases fail there; the new `pax_vec_schedule` passes all three of its tests.

## Load and timing

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PGDATABASE=phase1

python3 plans/vectorized-pax/phase1/laptop/benchmark.py load lineitem-sf10 hits
python3 plans/vectorized-pax/phase1/laptop/benchmark.py measure lineitem-sf10 hits
```

For each planner and `vec_exec.mode = off | on`, the harness captures an analyzed plan and then seven same-session counts. It discards the first timing and computes median/min/max over the remaining six. Stock and vectorized blocks alternate for each dataset and query.

- `timings.csv`: 84 raw timing samples.
- `summary.csv`: 12 median/min/max summaries.
- `plans.txt`: stock, scan-only, and batch-count plans with execution details.
- `load.tsv`: row counts, load durations, and relation sizes.
- `counts.txt`: exact q0/q1 results.
- `benchmark.py`: reproducible load and timing harness.

The build and load logs are retained beside this protocol. `nonvec-*.log` records a default `--enable-pax` build without Arrow. `datalake-*.log` records the out-of-tree datalake and shared-kit integration build.
