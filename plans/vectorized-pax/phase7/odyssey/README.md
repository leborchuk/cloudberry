# Reproducing the Odyssey ClickBench test

## Scope

This test compares a direct coordinator connection with Odyssey session pooling on the same one-million-row `hits_pax` table. Odyssey listens on TCP port `16432`; the Cloudberry coordinator listens on `15350`. The pooled route uses the `phase1` database and the current OS user. It is intended for the local trust-authenticated development cluster, not as a production authentication configuration.

Session pooling is required because every query configuration sets `optimizer`, `vec_exec.mode`, timezone, and DateStyle. It also allows separate client processes to reuse an established coordinator backend.

## Prerequisites

Install the build tools and development headers using the host's package manager. On Ubuntu, Odyssey needs CMake, a C compiler, OpenSSL, Flex, Bison, and PAM; LDAP is optional. The tested host already had GCC 13.3.0, CMake 3.28.3, OpenSSL 3.0.13, Flex 2.6.4, and Bison 3.8.2.

The following build needs no root privileges and installs only under `/tmp/cb-phase7`:

```bash
git clone https://github.com/yandex/odyssey.git /tmp/cb-phase7/odyssey-src
cmake -S /tmp/cb-phase7/odyssey-src \
  -B /tmp/cb-phase7/odyssey-build \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/cb-phase7/odyssey-build -j20
mkdir -p /tmp/cb-phase7/odyssey/bin /tmp/cb-phase7/odyssey/run
cp /tmp/cb-phase7/odyssey-build/sources/odyssey \
  /tmp/cb-phase7/odyssey/bin/odyssey
/tmp/cb-phase7/odyssey/bin/odyssey --version
```

Tested source commit: `e9f620f5fabdace6e2c657f0da5f6d36ad89d354` (`1.7.0-rc1`). The upstream CMake install rule hard-codes `/usr/bin`, which is why this local procedure copies the built binary instead of running `cmake --install`.

Run the upstream unit suite from its fixture directory:

```bash
cd /tmp/cb-phase7/odyssey-src/sources/tests
/tmp/cb-phase7/odyssey-build/sources/odyssey_test
```

The full suite passed in 33.3 seconds; output is saved in `unit-tests.log`. The tests use certificate paths relative to this working directory. The end-to-end database checks below separately verify Odyssey with Cloudberry.

## Start Odyssey

Start from the repository root:

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}

mkdir -p /tmp/cb-phase7/odyssey/run
cp plans/vectorized-pax/phase7/odyssey/odyssey.conf \
  /tmp/cb-phase7/odyssey/run/odyssey.conf
/tmp/cb-phase7/odyssey/bin/odyssey \
  /tmp/cb-phase7/odyssey/run/odyssey.conf
```

For a different installation, edit the absolute PID, log, and lock paths and the coordinator port in `odyssey.conf`. The listener is bound to `127.0.0.1`.

Verify query execution and connection reuse:

```bash
export PGHOST=127.0.0.1 PGPORT=16432 PGDATABASE=phase1
psql -XqAt -c \
  "SELECT pg_backend_pid(), current_setting('port'), count(*) FROM hits_pax;"
psql -XqAt -c \
  "SELECT pg_backend_pid(), current_setting('port'), count(*) FROM hits_pax;"
psql -XqAt -d console -c 'SHOW pools;'
```

Both queries must return `1000000`, port `15350`, and the same backend PID. `SHOW pools` shows the `phase1` session pool. The checked run reused backend PID `467209`.

Inspect or stop Odyssey with:

```bash
less /tmp/cb-phase7/odyssey/run/odyssey.log
kill "$(cat /tmp/cb-phase7/odyssey/run/odyssey.pid)"
```

## Run the matched benchmark

Run direct first and pooled second without other CPU-intensive work. `PGHOST=127.0.0.1` is necessary for Odyssey; the direct run deliberately uses the local socket. Each harness invocation executes all 43 queries with Postgres/ORCA and vectorization off/on. Each query has three timed executions in one client session; the hot value is the minimum of runs two and three.

```bash
export PGDATABASE=phase1
unset PGHOST
export PGPORT=15350
python3 plans/vectorized-pax/phase6/clickbench/run.py \
  --output plans/vectorized-pax/phase7/odyssey/direct
python3 plans/vectorized-pax/phase6/clickbench/validate_ties.py \
  --output plans/vectorized-pax/phase7/odyssey/direct

export PGHOST=127.0.0.1 PGPORT=16432
python3 plans/vectorized-pax/phase6/clickbench/run.py \
  --output plans/vectorized-pax/phase7/odyssey/pooled
python3 plans/vectorized-pax/phase6/clickbench/validate_ties.py \
  --output plans/vectorized-pax/phase7/odyssey/pooled
python3 plans/vectorized-pax/phase7/odyssey/compare.py
```

The harness accepts standard libpq environment variables. `--output` keeps each experiment's raw timings, plans, outputs, and validation separate. See [RESULTS.md](RESULTS.md) for the measured comparison. This sequential test measures proxy overhead, not connection-pool scalability; a concurrent-client benchmark is required for the latter.
