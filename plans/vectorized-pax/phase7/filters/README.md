# Reproducing PAX statistics experiments

Start the Cloudberry cluster and Odyssey as described in [../odyssey/README.md](../odyssey/README.md). From the repository root:

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PGDATABASE=phase1

# Build the combined min/max and Bloom copy and record load time.
PGPORT=15350 psql -X -v ON_ERROR_STOP=1 \
  -f plans/vectorized-pax/phase7/filters/setup.sql

# Full-suite comparisons through Odyssey.
export PGHOST=127.0.0.1 PGPORT=16432
python3 plans/vectorized-pax/phase6/clickbench/run.py \
  --table hits_pax_stats --sparse-filter on \
  --output plans/vectorized-pax/phase7/filters/stats-on
python3 plans/vectorized-pax/phase6/clickbench/validate_ties.py \
  --table hits_pax_stats \
  --output plans/vectorized-pax/phase7/filters/stats-on
python3 plans/vectorized-pax/phase6/clickbench/run.py \
  --table hits_pax_stats --sparse-filter off \
  --output plans/vectorized-pax/phase7/filters/stats-off

# Isolate min/max and Bloom effects on the predicate queries.
psql -XqAt -v ON_ERROR_STOP=1 \
  -f plans/vectorized-pax/phase7/filters/variants.sql
python3 plans/vectorized-pax/phase7/filters/variants.py

# Scan row counts and sparse-filter hit rates.
psql -X -v ON_ERROR_STOP=1 \
  -f plans/vectorized-pax/phase7/filters/profile.sql
python3 plans/vectorized-pax/phase7/filters/analyze.py
```

The original-table pooled control is `../odyssey/pooled/`. The scripts create only the experiment tables `hits_pax_stats`, `hits_pax_minmax`, `hits_pax_bloom`, and leave them available for inspection. See [RESULTS.md](RESULTS.md) for measurements and the recommended table options.
