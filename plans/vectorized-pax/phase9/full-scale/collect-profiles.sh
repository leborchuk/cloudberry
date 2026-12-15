#!/usr/bin/env bash
set -euo pipefail

ROOT=$(git rev-parse --show-toplevel)
WORK=${FULLSCALE_WORK:-/tmp/cb-fullscale}
RESULTS_DIR=${RESULTS_DIR:-$WORK/results/profiles}
WORK_MEM_KB=${WORK_MEM_KB:-1048576}
PLAN_QUERIES=${PLAN_QUERIES:-}
PROFILE_QUERIES=${PROFILE_QUERIES:-q29}
PROFILE_PLANNERS=${PROFILE_PLANNERS:-off}
PROFILE_MODES=${PROFILE_MODES:-off on}
PROFILE_REPEATS=${PROFILE_REPEATS:-1}
PGDATABASE=${PGDATABASE:-clickbench}
PGHOST=${PGHOST:-127.0.0.1}
PGPORT=${PGPORT:-16432}
export PGHOST PGPORT PGDATABASE
export LD_LIBRARY_PATH="$WORK/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export FLAMEGRAPH_DIR=${FLAMEGRAPH_DIR:-$WORK/FlameGraph}

mkdir -p "$RESULTS_DIR/plans" "$RESULTS_DIR/perf"
if [ -n "$PLAN_QUERIES" ]; then
  PLAN_ARGS=(--queries "$PLAN_QUERIES")
else
  PLAN_ARGS=()
fi
python3 "$ROOT/plans/vectorized-pax/phase9/full-scale/collect_plans.py" \
  --table hits_pax --work-mem-kb "$WORK_MEM_KB" \
  --output "$RESULTS_DIR/plans" "${PLAN_ARGS[@]}"

for query in $PROFILE_QUERIES; do
  for planner in $PROFILE_PLANNERS; do
    for mode in $PROFILE_MODES; do
      python3 "$ROOT/plans/vectorized-pax/phase9/full-scale/profile_query.py" "$query" \
        --table hits_pax --planner "$planner" --mode "$mode" \
        --repeats "$PROFILE_REPEATS" --work-mem-kb "$WORK_MEM_KB" \
        --output "$RESULTS_DIR/perf/$query-planner-$planner-vector-$mode"
    done
  done
done

python3 - "$RESULTS_DIR" <<'PY'
import hashlib
from pathlib import Path
import sys
root = Path(sys.argv[1])
with (root / "SHA256SUMS").open("w") as output:
    for path in sorted(p for p in root.rglob("*") if p.is_file() and p.name != "SHA256SUMS"):
        digest = hashlib.sha256()
        with path.open("rb") as source:
            for block in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(block)
        output.write(f"{digest.hexdigest()}  {path.relative_to(root)}\n")
PY
