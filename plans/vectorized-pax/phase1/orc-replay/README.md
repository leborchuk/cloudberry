# Replay one PAX micro-partition through OrcGroup::ReadTuple

This test opens copied PAX files, decodes each group with the installed build's `OrcReader`, and calls the group's `ReadTuple` directly. It runs inside a local Cloudberry backend to reuse PostgreSQL and PAX runtime initialization. The database only hosts the temporary C function. The original source tables are unnecessary at replay time.

## Fixtures and expected results

| File | Source | Physical rows |
| --- | --- | ---: |
| `hits-content0-block0.porc` | Phase 0 ClickBench `phase0.hits_pax`, content 0, micro-partition 0. Zstandard level 1. | 83,856 |
| `mixed-content1-block0.porc` | Small PAX table written by the same Phase 0 server, content 1, micro-partition 0. Zstandard level 1. | 12,000 |

The mixed table's rows came from this SQL:

```sql
CREATE TABLE mixed (javaenable smallint NOT NULL, userid bigint, shard integer NOT NULL)
USING pax WITH (compresstype=zstd, compresslevel=1) DISTRIBUTED BY (shard);
INSERT INTO mixed
SELECT (i % 31)::smallint,
       CASE WHEN i * 13 % 97 < 29 THEN NULL ELSE i::bigint * 900000001 + 7 END,
       1
FROM generate_series(1, 12000) i;
```

The expected counts and digests were generated independently from ordered SQL exports on the owning segments in utility mode. The digest includes the physical row ordinal, each selected column's null flag, and each present value in order. The mixed delete case injects a synthetic visibility map over the saved file. It hides offsets with `offset % 31 < 4` and the final eight rows, exercising deleted runs, nullable packed offsets across deletes, and an invisible suffix. It leaves 10,444 visible rows. Two additional modes cover a long run (`31 <= offset < 8000` plus the final eight rows, leaving 4,023 rows) and an entirely invisible group (zero rows).

To regenerate the oracle from the original tables, export through the content-0 and content-1 utility connections respectively. The CTID cutoff below selects micro-partition 0 for this PAX CTID layout.

```sql
COPY (SELECT ctid, javaenable, userid FROM hits_pax
      WHERE ctid < '(256,0)'::tid ORDER BY ctid) TO STDOUT;
COPY (SELECT ctid, javaenable, userid FROM orc_replay_fixture.mixed
      ORDER BY ctid) TO STDOUT;
```

Run `python3 oracle.py hits.tsv mixed.tsv` against those exports and compare its output with `expected.txt`. Verify the copied files with `sha256sum -c SHA256SUMS` from this directory.

## Run

From the repository root, with the local Phase 1 cluster running:

```bash
export PGPORT=15350 PGDATABASE=phase1
export PG_CONFIG=/tmp/cb-phase1/install/bin/pg_config
export PAX_SOURCE=/tmp/cb-phase1/src/contrib/pax_storage/src/cpp
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
plans/vectorized-pax/phase1/orc-replay/run.sh
REPEATS=100 plans/vectorized-pax/phase1/orc-replay/run.sh
```

Use a local database superuser because the runner loads a temporary C function. The backend must be able to read the repository fixtures and the temporary module file. For a candidate, point `PG_CONFIG`, `PAX_SOURCE`, and the database connection at the **same candidate build**. The runner compiles against that build's headers and links its `pax.so`. Set `CASE=hits-narrow` or another case name to run one case.

Every case starts with a correctness pass. The timed passes open and decode a fresh group outside the measurement window, then time only the loop calling `ReadTuple` and counting rows. `scan_ns_per_row` is the accumulated loop time divided by the number of returned rows across the timed passes. The all-deletes case has no per-row value. This measures a warm, already-decoded group. It leaves out decompression, disk I/O, SQL dispatch, and the rest of the executor. The harness binds the two projected slot types. It does not exercise dropped attributes, schema defaults, or cross-group handoffs with these fixtures.

## Perf capture

With perf access configured as in the Phase 0 protocol, capture a replay backend from the repository root:

```bash
python3 plans/vectorized-pax/phase1/orc-replay/capture.py hits-narrow --repeats 10000
python3 plans/vectorized-pax/phase1/orc-replay/capture.py mixed-deletes --repeats 10000
```

The script compiles against `PG_CONFIG` and `PAX_SOURCE`, performs a correctness pass, and attaches `perf record` to that backend for the timed passes. It uses user-space `cycles` at 199 Hz with 8 KiB DWARF call graphs, falling back to `cpu-clock:u`. The default `perf/CASE-final.*` artifacts include raw perf data, query output, session metadata, decoded stacks, a symbol report, folded stacks, and an SVG flamegraph. Whole-backend profiles include fresh group decode outside the internal scan timer.

For the end-to-end SQL capture, disable batch execution explicitly and use the Phase 0 harness with the Phase 1 environment:

```bash
source /tmp/cb-phase1/install/cloudberry-env.sh
source /tmp/cb-phase1/src/gpAux/gpdemo/gpdemo-env.sh
export LD_LIBRARY_PATH=/tmp/cb-phase0/arrow/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
python3 plans/vectorized-pax/phase0/laptop/capture.py lineitem_sf10_pax \
  --planner off --repeats 5 \
  --output plans/vectorized-pax/phase1/orc-replay/perf/lineitem-sf10-sql-final
```

## Make one change at a time

1. **Record the baseline.** Build an optimized PAX variant with symbols and frame pointers. Run the four correctness cases, then collect at least seven samples with `REPEATS=100`. Keep the median and range by case. Record the revision, build flags, and core class. Alternate baseline and candidate runs on the same core class after making each change. The narrow case measures fixed-width row cost, the two-column cases expose projection and null handling, and the delete case exposes visibility traversal.
2. **Bound the visibility loop.** Put the group-end check before the visibility bitmap test. Run all four cases, paying particular attention to `mixed-deletes`. Keep this as a separate correctness patch so it does not blur the performance comparison.
3. **Bind projected columns once.** Build the compact read list when the sequential reader first has a group and its slot descriptor. Preserve the existing empty-projection, dropped-column, and missing-attribute behavior. Place the bind on a path the direct replay also exercises, such as a lazy first-read initialization in the group. If binding happens in the caller, update the replay to invoke the same initialization inside the timed interval. Compare narrow and two-column scans, and run the existing PAX default-column and dropped-column tests before accepting the change.
4. **Separate nullable and non-null loops.** Cache the bitmap and running null count beside each nullable entry. Check both mixed-case digests. If narrow improves but the mixed cases regress, keep the binding change and revisit the layout before adding a specialization.
5. **Try the one-column fixed-width fast path.** Start with `int2`, which the hits fixture exercises. Bind the typed buffer only when the actual representation is compatible. Compare `hits-narrow` against step 4, and require the other cases to retain their results and throughput. Add an `int4` case or recheck SF10 before extending the optimization to that type.
6. **Try range counting for deleted runs if it matters.** Update each projected nullable column with the number of nulls in the skipped interval. Compare `mixed-deletes` against step 5 and check that `mixed-wide` remains flat. Extend coverage to long runs and entirely invisible groups before accepting the optimization.
7. **Check the winner end to end.** Repeat the Phase 0 SQL count comparison on the same build with batch execution disabled. For hardware attribution, attach `perf record` to the backend doing the replay and inspect `OrcGroup::ReadTuple` and `PaxCommColumn::GetDatum` in the profile. A whole-backend `perf stat` capture also includes group decode and validation, so label it accordingly. For branch and cache comparisons, use the same core class and keep its PMU events separate. Use the replay's internal timing as the scan-only comparison.

The baseline, all intermediate samples, the accepted final results, rejected range-counting experiment, SQL timings, perf data, and flamegraphs are retained here. See [REPORT.md](REPORT.md) for the comparison and conclusions. Restart the test cluster after installing a replacement `pax.so`, because running backends retain the library loaded at startup.
