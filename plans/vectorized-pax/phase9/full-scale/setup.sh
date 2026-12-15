#!/usr/bin/env bash
set -euo pipefail

ROOT=$(git rev-parse --show-toplevel)
WORK=${FULLSCALE_WORK:-/tmp/cb-fullscale}
ARROW_PREFIX=${ARROW_PREFIX:-$WORK/arrow}
INSTALL_PREFIX=${INSTALL_PREFIX:-$WORK/install}
DATA_FILE=${DATA_FILE:-$WORK/data/hits.tsv.gz}
EXPECTED_ROWS=${EXPECTED_ROWS:-99999493}
SEGMENTS=${SEGMENTS:-8}
PORT_BASE=${PORT_BASE:-15350}
ODYSSEY_PORT=${ODYSSEY_PORT:-16432}
PGDATABASE=${PGDATABASE:-clickbench}
BUILD_JOBS=${BUILD_JOBS:-$(nproc)}
ARROW_VERSION=${ARROW_VERSION:-20.0.0}

mkdir -p "$WORK"/{data,run,results} "$ARROW_PREFIX" "$INSTALL_PREFIX"
for command in git gcc g++ make cmake pkg-config curl python3 perl; do
  command -v "$command" >/dev/null || { echo "Missing required command: $command" >&2; exit 1; }
done

export PKG_CONFIG_PATH="$ARROW_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
if ! pkg-config --exists arrow parquet; then
  echo "Building Apache Arrow/Parquet $ARROW_VERSION under $ARROW_PREFIX"
  mkdir -p "$WORK/src"
  if [ ! -d "$WORK/src/arrow/.git" ]; then
    git clone --branch "apache-arrow-$ARROW_VERSION" --depth 1 \
      https://github.com/apache/arrow.git "$WORK/src/arrow"
  fi
  cmake -S "$WORK/src/arrow/cpp" -B "$WORK/src/arrow-build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$ARROW_PREFIX" \
    -DARROW_PARQUET=ON \
    -DARROW_WITH_ZSTD=ON \
    -DARROW_WITH_LZ4=ON \
    -DARROW_WITH_ZLIB=ON \
    -DARROW_DEPENDENCY_SOURCE=BUNDLED \
    -DARROW_BUILD_SHARED=ON \
    -DARROW_BUILD_STATIC=OFF \
    -DARROW_BUILD_TESTS=OFF \
    -DARROW_BUILD_BENCHMARKS=OFF \
    -DARROW_BUILD_EXAMPLES=OFF
  cmake --build "$WORK/src/arrow-build" -j"$BUILD_JOBS"
  cmake --install "$WORK/src/arrow-build"
fi
pkg-config --modversion arrow parquet

if [ ! -x "$INSTALL_PREFIX/bin/postgres" ]; then
  git -C "$ROOT" submodule update --init --recursive
  cd "$ROOT"
  ./configure \
    --prefix="$INSTALL_PREFIX" \
    --enable-orca --enable-pax --enable-vec-exec \
    CFLAGS='-O2 -g -fno-omit-frame-pointer' \
    CXXFLAGS='-O2 -g -fno-omit-frame-pointer' \
    PKG_CONFIG_PATH="$PKG_CONFIG_PATH"
  make -j"$BUILD_JOBS" install
fi

source "$INSTALL_PREFIX/cloudberry-env.sh"
export LD_LIBRARY_PATH="$ARROW_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
if ! pg_isready -h 127.0.0.1 -p "$PORT_BASE" >/dev/null 2>&1; then
  if [ -d "$ROOT/gpAux/gpdemo/datadirs" ]; then
    echo "Demo data directories exist but the coordinator is unavailable on $PORT_BASE." >&2
    echo "Start the existing cluster or move those directories aside before rerunning setup." >&2
    exit 1
  fi
  export PORT_BASE NUM_PRIMARY_MIRROR_PAIRS="$SEGMENTS"
  export WITH_MIRRORS=false WITH_STANDBY=false
  make -C "$ROOT/gpAux/gpdemo" create-demo-cluster
fi
source "$ROOT/gpAux/gpdemo/gpdemo-env.sh"
export PGHOST=127.0.0.1 PGPORT="$PORT_BASE" PGDATABASE
if ! psql -XqAt -d postgres -c "SELECT 1 FROM pg_database WHERE datname='$PGDATABASE'" | grep -q 1; then
  createdb "$PGDATABASE"
fi

if [ ! -f "$DATA_FILE" ]; then
  curl -L --fail --retry 5 --continue-at - \
    -o "$DATA_FILE" https://datasets.clickhouse.com/hits_compatible/hits.tsv.gz
fi
if ! psql -XqAt -c "SELECT to_regclass('public.hits_pax') IS NOT NULL" | grep -q t; then
  psql -X -v ON_ERROR_STOP=1 -f "$ROOT/plans/vectorized-pax/phase9/full-scale/schema.sql"
  psql -X -v ON_ERROR_STOP=1 <<SQL
\timing on
\copy hits_pax FROM PROGRAM 'gzip -dc $DATA_FILE' WITH (FORMAT text, DELIMITER E'\t')
SQL
fi
psql -X -v ON_ERROR_STOP=1 -f "$ROOT/plans/vectorized-pax/phase9/full-scale/indexes.sql"
ROWS=$(psql -XqAt -c 'SELECT count(*) FROM hits_pax')
if [ "$ROWS" != "$EXPECTED_ROWS" ]; then
  echo "Expected $EXPECTED_ROWS rows, found $ROWS" >&2
  exit 1
fi

if [ ! -x "$WORK/odyssey/bin/odyssey" ]; then
  if [ ! -d "$WORK/src/odyssey/.git" ]; then
    git clone https://github.com/yandex/odyssey.git "$WORK/src/odyssey"
  fi
  cmake -S "$WORK/src/odyssey" -B "$WORK/src/odyssey-build" -DCMAKE_BUILD_TYPE=Release
  cmake --build "$WORK/src/odyssey-build" -j"$BUILD_JOBS"
  mkdir -p "$WORK/odyssey/bin"
  cp "$WORK/src/odyssey-build/sources/odyssey" "$WORK/odyssey/bin/odyssey"
fi
mkdir -p "$WORK/odyssey/run"
sed "s|/tmp/cb-fullscale|$WORK|g; s|__DATABASE__|$PGDATABASE|g; s|__COORDINATOR_PORT__|$PORT_BASE|g; s|__ODYSSEY_PORT__|$ODYSSEY_PORT|g" \
  "$ROOT/plans/vectorized-pax/phase9/full-scale/odyssey.conf" \
  > "$WORK/odyssey/run/odyssey.conf"
if [ ! -f "$WORK/odyssey/run/odyssey.pid" ] || ! kill -0 "$(cat "$WORK/odyssey/run/odyssey.pid")" 2>/dev/null; then
  "$WORK/odyssey/bin/odyssey" "$WORK/odyssey/run/odyssey.conf"
fi

if [ ! -d "$WORK/FlameGraph/.git" ]; then
  git clone --depth 1 https://github.com/brendangregg/FlameGraph.git "$WORK/FlameGraph"
fi

export PGPORT="$ODYSSEY_PORT"
{
  date --iso-8601=seconds
  git -C "$ROOT" rev-parse HEAD
  psql -XqAt -c 'SELECT version()'
  psql -XqAt -c 'SELECT pg_backend_pid(), current_setting('"'"'port'"'"'), count(*) FROM hits_pax'
  psql -XqAt -c 'SELECT pg_backend_pid(), current_setting('"'"'port'"'"'), count(*) FROM hits_pax'
  psql -XqAt -d console -c 'SHOW pools'
} > "$WORK/results/setup-connections.txt" 2>&1

cat <<EOF
Setup is complete.
Rows: $ROWS; segments: $SEGMENTS; coordinator: $PORT_BASE; Odyssey: $ODYSSEY_PORT.
Connection verification: $WORK/results/setup-connections.txt
Next: $ROOT/plans/vectorized-pax/phase9/full-scale/run-benchmark.sh
EOF
