# Experimental Velox aggregate engine

Read [ANALYSIS.md](ANALYSIS.md) for the performance diagnosis and the changes required for a real Velox executor.

## Integration

`USE_VELOX=ON` adds `vec_exec.engine=velox`. The default remains `native`, and a normal PAX build has no Velox dependency. Velox receives the same PAX Arrow batches as the native kernel through the Arrow C data interface. It uses streaming aggregate accumulators and emits the existing Cloudberry partial-state Datums; it does not add executor nodes or plan stages.

The prototype accepts only ungrouped direct aggregates with matching semantics:

- `count(*)`, `count(value)`, including text and date inputs;
- `sum(smallint)` and `sum(integer)`;
- numeric and date `min`/`max`;
- an existing vector filter selection, including an empty selection.

Grouped aggregation, expressions, distinct, average, wide-integer sum, text min/max, and other types use the native kernel as a whole. Average is excluded because Velox's integer intermediate state stores a floating-point sum, while Cloudberry needs an exact integer partial state. The `avg_fallback` benchmark case verifies this fallback.

## Source revisions and local dependencies

The experiment uses the revisions from the official ClickBench Velox/Axiom entry:

```bash
git clone https://github.com/facebookincubator/axiom.git /tmp/cb-phase7/axiom-src
git -C /tmp/cb-phase7/axiom-src checkout 717cf92d970bae3e2803abaacf987345cfb01a2b
git -C /tmp/cb-phase7/axiom-src submodule update --init --depth 1 velox
# Velox commit: 3221d03fc546a290c01b6a511068f7d8bc148365
patch -d /tmp/cb-phase7/axiom-src/velox -p1 \
  < plans/vectorized-pax/phase7/velox/local-build.patch
```

The build patch removes the unused `exec/rpc` target, which otherwise requires FBThrift, and disables the static gflags variant so glog, Folly, Velox, and PAX share one dynamic flag registry. The Arrow bridge itself does not link libarrow. Current Velox HEAD (`e214f126a910e43f438118b0048f1392c67648b9`) was also tried, but its bundled Folly patch did not apply; the pinned revision avoids that incompatibility.

The host lacks several development packages. They were downloaded and extracted locally rather than installed with sudo:

```bash
mkdir -p /tmp/cb-phase7/debs /tmp/cb-phase7/sysroot
cd /tmp/cb-phase7/debs
apt-get download \
  libdouble-conversion-dev libevent-dev libsodium-dev liblz4-dev \
  libzstd-dev libsnappy-dev libxxhash-dev libbz2-dev \
  libboost1.83-dev libboost-atomic1.83-dev libboost-context1.83-dev \
  libboost-date-time1.83-dev libboost-filesystem1.83-dev \
  libboost-program-options1.83-dev libboost-regex1.83-dev \
  libboost-thread1.83-dev libboost-system1.83-dev \
  libboost-chrono1.83-dev libboost-serialization1.83-dev \
  libboost-atomic1.83.0 libboost-context1.83.0 \
  libboost-date-time1.83.0 libboost-filesystem1.83.0 \
  libboost-program-options1.83.0 libboost-regex1.83.0 \
  libboost-thread1.83.0 libboost-system1.83.0 \
  libboost-chrono1.83.0t64 libboost-serialization1.83.0 \
  libevent-2.1-7t64 libzstd1 libdouble-conversion3 libsodium23 \
  liblz4-1 libsnappy1v5 libbz2-1.0 libxxhash0
for package in ./*.deb; do dpkg-deb -x "$package" /tmp/cb-phase7/sysroot; done
```

Folly requires newer io_uring definitions than the host liburing headers provide. Build liburing locally:

```bash
git clone --depth 1 --branch liburing-2.12 \
  https://github.com/axboe/liburing.git /tmp/cb-phase7/liburing-src
cd /tmp/cb-phase7/liburing-src
./configure --prefix=/tmp/cb-phase7/sysroot/usr \
  --libdir=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu
make -j6
make install
```

## Build Velox

The tested build disables tests, connectors, file formats, Spark, geospatial support, and the runner. Shared dependencies avoid linking non-PIC distribution `.a` files into Folly.

```bash
export INSTALL_PREFIX=/tmp/cb-phase7/velox-system-deps
export DEPENDENCY_DIR=/tmp/cb-phase7/velox-system-download
export VELOX_DEPENDENCY_SOURCE=AUTO Boost_SOURCE=SYSTEM
cmake -S /tmp/cb-phase7/axiom-src/velox \
  -B /tmp/cb-phase7/velox-system-build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/tmp/cb-phase7/velox-system-install \
  -DCMAKE_PREFIX_PATH=/tmp/cb-phase7/sysroot/usr \
  -DCMAKE_INCLUDE_PATH=/tmp/cb-phase7/sysroot/usr/include \
  -DCMAKE_LIBRARY_PATH=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu \
  -DLIBURING_INCLUDE_DIR=/tmp/cb-phase7/sysroot/usr/include \
  -DLIBURING_LIBRARY=/tmp/cb-phase7/sysroot/usr/lib/liburing.so \
  -DLIBEVENT_LIB=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu/libevent.so \
  -DDOUBLE_CONVERSION_LIBRARY=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu/libdouble-conversion.so \
  -DBZIP2_LIBRARY_RELEASE=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu/libbz2.so \
  -DLZ4_LIBRARY_RELEASE=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu/liblz4.so \
  -DZSTD_LIBRARY_RELEASE=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu/libzstd.so \
  -DSNAPPY_LIBRARY_RELEASE=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu/libsnappy.so \
  -DLIBSODIUM_LIBRARY=/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu/libsodium.so \
  -DVELOX_BUILD_TESTING=OFF -DVELOX_MONO_LIBRARY=ON \
  -DVELOX_BUILD_SHARED=ON -DVELOX_ENABLE_HIVE_CONNECTOR=OFF \
  -DVELOX_ENABLE_TPCH_CONNECTOR=OFF -DVELOX_ENABLE_TPCDS_CONNECTOR=OFF \
  -DVELOX_ENABLE_SPARK_FUNCTIONS=OFF -DVELOX_ENABLE_ICEBERG_FUNCTIONS=OFF \
  -DVELOX_ENABLE_GEO=OFF -DVELOX_ENABLE_PARQUET=OFF \
  -DVELOX_BUILD_RUNNER=OFF -DVELOX_ENABLE_ARROW=OFF
cmake --build /tmp/cb-phase7/velox-system-build --target velox -j6
```

The job count is intentionally limited to six because Velox/Folly translation units have high memory peaks.

## Build PAX and run

Copy the repository changes to the build copy, configure the optional engine, and install PAX. Preserve the native library first:

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
cp "$(pg_config --pkglibdir)/pax.so" /tmp/cb-phase7/pax-native.so
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export PKG_CONFIG_PATH=/tmp/cb-phase0/arrow/lib/pkgconfig
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib:/tmp/cb-phase7/sysroot/usr/lib/x86_64-linux-gnu:/tmp/cb-phase7/sysroot/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}

cmake -S /tmp/cb-phase1/src/contrib/pax_storage \
  -B /tmp/cb-phase1/src/contrib/pax_storage/build-velox \
  -DCMAKE_INSTALL_PREFIX=/tmp/cb-phase1/install \
  -DUSE_VELOX=ON \
  -DVELOX_ROOT=/tmp/cb-phase7/axiom-src/velox \
  -DVELOX_BUILD_ROOT=/tmp/cb-phase7/velox-system-build \
  -DVELOX_EXTRA_INCLUDE_DIRS=/tmp/cb-phase7/sysroot/usr/include
cmake --build /tmp/cb-phase1/src/contrib/pax_storage/build-velox \
  --target pax -j6
cp /tmp/cb-phase1/src/contrib/pax_storage/build-velox/src/cpp/libpax.so \
  "$(pg_config --pkglibdir)/pax.so.velox"
mv "$(pg_config --pkglibdir)/pax.so.velox" "$(pg_config --pkglibdir)/pax.so"
gpstop -ra -M fast
```

PAX embeds the path to the Velox build library as an rpath. The local sysroot library path is needed for dependencies loaded through Folly.

Create the correctness table and run through the already configured Odyssey endpoint:

```bash
export PGHOST=127.0.0.1 PGPORT=16432 PGDATABASE=phase1
psql -XqAt -v ON_ERROR_STOP=1 \
  -f plans/vectorized-pax/phase7/velox/setup.sql
python3 plans/vectorized-pax/phase7/velox/benchmark.py
```

The harness compares native and Velox output bytes and writes five raw samples per engine to `timings.csv`. See [RESULTS.md](RESULTS.md) for the outcome. Build attempts are preserved in `configure*.log`, `build*.log`, and `adapter-syntax.log`.

Restore the original native library after the experiment with:

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
cp /tmp/cb-phase7/pax-native.so "$(pg_config --pkglibdir)/pax.so.native"
mv "$(pg_config --pkglibdir)/pax.so.native" "$(pg_config --pkglibdir)/pax.so"
gpstop -ra -M fast
```
