#!/usr/bin/env bash
set -euo pipefail

ROOT=$(git rev-parse --show-toplevel)
WORK=${FULLSCALE_WORK:-/tmp/cb-fullscale}
RESULTS_DIR=${RESULTS_DIR:-$WORK/results/timings}
WORK_MEM_KB=${WORK_MEM_KB:-1048576}
PGDATABASE=${PGDATABASE:-clickbench}
PGHOST=${PGHOST:-127.0.0.1}
PGPORT=${PGPORT:-16432}
export PGHOST PGPORT PGDATABASE
export LD_LIBRARY_PATH="$WORK/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mkdir -p "$RESULTS_DIR"

{
  date --iso-8601=seconds
  echo "revision $(git -C "$ROOT" rev-parse HEAD)"
  echo "work_mem_kb $WORK_MEM_KB"
  echo "results_dir $RESULTS_DIR"
  echo "connection $PGHOST:$PGPORT/$PGDATABASE"
  uname -a
  lscpu
  free -h
  df -h "$WORK"
  "$WORK/install/bin/postgres" --version
  psql -XqAt -c 'SELECT version()'
  psql -XqAt -c "SELECT name, setting FROM pg_settings WHERE name IN ('work_mem','maintenance_work_mem','max_connections','enable_parallel','optimizer','vec_exec.mode')"
  psql -XqAt -c "SELECT count(*) AS rows, pg_total_relation_size('hits_pax') AS total_bytes, pg_relation_size('hits_pax') AS table_bytes FROM hits_pax"
  psql -XqAt -c "SELECT indexname, indexdef FROM pg_indexes WHERE tablename='hits_pax' ORDER BY indexname"
  perf --version || true
  sysctl kernel.perf_event_paranoid || true
} > "$RESULTS_DIR/environment.txt" 2>&1

python3 "$ROOT/plans/vectorized-pax/phase6/clickbench/run.py" \
  --table hits_pax --sparse-filter on \
  --work-mem-kb "$WORK_MEM_KB" \
  --output "$RESULTS_DIR"
python3 "$ROOT/plans/vectorized-pax/phase6/clickbench/validate_ties.py" \
  --table hits_pax --output "$RESULTS_DIR"
python3 "$ROOT/plans/vectorized-pax/phase6/clickbench/summarize.py" \
  --output "$RESULTS_DIR"

(
  cd "$RESULTS_DIR"
  sha256sum environment.txt timings.csv summary.csv results.json plans.txt \
    deterministic-results.json RESULTS.md > SHA256SUMS
)
cat "$RESULTS_DIR/RESULTS.md"
