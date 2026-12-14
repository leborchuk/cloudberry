# vectorized_pax — plan and architecture

Status: living plan. See the Phase 0/1 reports, the [Phase 2–5 implementation report](vectorized-pax/phase2/REPORT.md), and the [Phase 6 implementation report](vectorized-pax/phase6/REPORT.md); later work remains subject to the measurements and limitations in those reports.
v2: scoring model verified, pipeline architecture, phasing reworked after review.
v3: Arrow-region model (source-agnostic marking/growth/boundary, EXPLAIN
reflection), datalake_fdw Arrow kit reuse, pluggable batch sources,
"Planned architecture" overview section.
v4: Combined-score math corrected (+ calculator script), Arrow kit as
opt-in static library (not src/common), refusal rules + runtime-filter
pushdown in the region model, phase resequencing (datalake source to
phase 2, metadata count conditional), min/max + HAVE_INT128 rows in the
boundary table.
v5: 15x attributed to Cloudberry 1.5.3 (re-baseline first), published
setup facts (14 primaries/one disk/no mirrors/defaults, enable_parallel
off), pooler correction (fresh session per timed run pays gang creation
inside \timing; pooler = tuned-entry rules question), Workstream B
restructured (B1 version upgrade, B2 tuned entry), calculator --solve fix.

## 1. Goal

Make Cloudberry competitive on ClickBench: today the published Cloudberry
result ([c8g.metal-48xl, 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json))
is roughly **15x slower than ClickHouse** on the same machine class — and
it was measured on **Cloudberry 1.5.3**, not current main (section 2), so
the true current gap is unknown until Phase 0 re-baselines it. Target:
**≤ 2x slower** on the Combined metric (see 2.2 — this includes load time and
data size, not only query speed).

How, in two moves:

1. Store the data as **PAX** (`contrib/pax_storage/`) instead of the AOCO
   layout the published result uses.
2. Make PAX fast: read it **column-at-a-time as Arrow batches** and process
   those batches with **vectorized operators** inside Cloudberry's executor,
   converting to `Datum`/tuples only at the boundary where rows leave the
   vectorized subtree. The batch source is pluggable: **datalake_fdw**
   (Parquet/Iceberg) feeds the same pipeline, and its existing Arrow kit —
   vmem-tracked memory pool, C-ABI batch reader, Arrow→Datum decoder — is
   reused rather than rewritten (5.1).

First milestone: `SELECT count(*)` and `SELECT avg(...)` — understand and
build the full path for these, then generalize. They are the vehicle, not
the goal: section 8 shows they carry little scoring weight by themselves.

This is deliberately **not** the cloudberry-datafusion approach
([MisterRaindrop/cloudberry-datafusion](https://github.com/MisterRaindrop/cloudberry-datafusion)),
which replaces whole plan slices with a DataFusion engine. We replace
**individual operations** (scan, filter, aggregate) with vectorized ones,
keep Cloudberry's executor and motion layer in charge, and keep data in
Arrow between our operators.

In parallel, we fix the **ClickBench Cloudberry setup itself** (section 7,
workstream B): the published configuration is weak (AOCO instead of PAX, a
useless btree index, no tuning), and the eventual submission should show
PAX + vectorized execution.

## Planned architecture

The consolidated picture, in one place. Details and rationale live in the
sections referenced below.

**Essence.** Cloudberry keeps planning and executing queries exactly as
today. After planning, a rewrite pass finds the parts of the plan tree that
can run on Arrow batches — an *Arrow region* — replaces each region with a
single vectorized CustomScan node, and converts back to ordinary tuples at
the region's top edge. Everything outside a region — motions, final
aggregates, sort, DML, the coordinator — is stock Cloudberry, untouched.

**The lifecycle of a query** (e.g. ClickBench q1, `SELECT COUNT(*) FROM
hits WHERE AdvEngineID <> 0`):

1. **Plan** — the Postgres planner or ORCA plans normally; the rewrite
   never changes plan choice, only execution (5.3).
2. **Mark and grow** — the rewrite walks the finished tree: the PAX scan
   of `hits` is a batch-capable source → marked Arrow-producing (rule 1);
   the `Filter` and the partial `Agg(count)` have vectorized
   implementations → rewritten and marked (rule 2). The Gather Motion has
   no vectorized implementation — it is the **Datum boundary** (rule 3).
3. **Replace** — the region (scan + filter + partial agg) becomes one
   CustomScan `VecRegion` node carrying its operator pipeline.
4. **Execute on each segment** — VecScan reads PAX one ORC group at a
   time, decoded straight into Arrow batches (vmem-tracked memory, no
   Arrow threads, C++ exceptions contained at the ABI); VecFilter applies
   `AdvEngineID <> 0` as a selection vector; VecAgg counts through the
   selection. No per-row slots, no per-row memory-context switches, no
   per-row virtual calls.
5. **Cross the boundary once** — the region emits the same partial
   transition value the stock partial Agg would have emitted (`int8` for
   count; serialized `bytea` via the stock serialize functions for
   `internal` states), one tuple per segment.
6. **Finish stock** — Gather Motion, final Agg on the coordinator, result
   to the client, all unchanged, bit-identical to today.

**Components** (each with its home section):

- **Batch sources** (5.1) — anything that can stream Arrow batches into a
  region: PAX relations (new reader reviving `storage/vec/`), datalake_fdw
  (Parquet/Iceberg via its existing `FormatReader.next_batch`); the source
  table is open-ended (an Arrow-carrying Motion is the designated future
  entry for vectorizing across regions).
- **Shared Arrow kit** (5.1) — reused from datalake_fdw, packaged as a
  small static library (`gpcontrib/arrow_kit`) built only when Arrow is
  present (opt-in, like `--enable-datalake-fdw`; without Arrow, PAX builds
  and runs its row path unchanged): vmem-tracked `arrow::MemoryPool`
  (Arrow memory visible to `statement_mem`/`gp_vmem_protect_limit`),
  pure-C Arrow→Datum decode (`dl_arrow_decode`), C++ exception containment
  (`DL_ABI_GUARD`), Arrow thread pools off.
- **Operator capability table** (5.3) — the vectorized implementations the
  rewrite can substitute: VecScan (phase 1), VecAgg ungrouped (phase 2),
  VecFilter (phase 3), VecHashAgg grouped (phase 4), VecProject (as
  needed). Each phase adds table entries, not new plumbing.
- **Kernel engines** (5.2, 5.5) — the operators' inner loops behind a
  narrow ABI (`open/push/finish` over Arrow arrays): hand-written native
  kernels by default; Velox and DataFusion as deferred, flag-gated
  experiments compared only after phase 4, when group-by/string workloads
  can actually distinguish them.
- **The Datum boundary** (5.3, 5.4) — singular and explicit: batches become
  slots via `dl_arrow_decode`; aggregate outputs are byte-identical to the
  stock partial Agg (same transition values, same stock serialization).
- **Plan integration and observability** (5.3) — a `planner_hook` wrapper
  (planner-agnostic: covers Postgres planner and ORCA), GUCs
  `vec_exec.mode = off | explain | on` and `vec_exec.engine`, and EXPLAIN
  that shows each region's operator chain, the boundary line, and the
  reason any candidate stayed stock.

**What deliberately stays stock:** the coordinator, motions (until/unless
the Arrow-carrying Motion lands), final aggregates, sorts and limits
(phase 5 adds late materialization below them), joins (phase 6+), DML,
catalogs, and the PAX file format itself.

## 2. Baseline facts

- ClickBench is one table, `hits`, 99'997'497 rows, 105 columns (mostly
  `smallint`/`int`/`bigint`/`text`), 43 queries. Query mix:
  - q0, q2, q3, q6: ungrouped aggregates without `WHERE` (`count(*)`,
    `sum`+`count`+`avg`, `avg`, `min`/`max`).
  - q1: `count(*)` with a simple `WHERE` (`AdvEngineID <> 0`).
  - q4, q5: `count(distinct)`.
  - q7–q19: `GROUP BY` + `count`/`count(distinct)`, `ORDER BY ... LIMIT 10`.
  - q20–q22: `LIKE '%...%'` filters.
  - q23–q26: full-scan `ORDER BY ... LIMIT` (top-k over ~100 columns).
  - q27–q42: heavier group-bys, expressions (`length`, `regexp_replace`,
    `date_trunc`), the 90-column `sum` (q29), and the selective
    `CounterID = 62 AND EventDate ...` queries (q37–q42).
- The published Cloudberry run creates `hits` as **AOCO**
  (`appendoptimized=true, orientation=column, compresstype=zstd`,
  [create.sql](https://raw.githubusercontent.com/ClickHouse/ClickBench/main/cloudberry/create.sql)),
  not PAX. So the 15x gap is measured against a *column* store already; the
  gap is in the **row-at-a-time execution**, not only in storage layout.
- **The 15x describes Cloudberry 1.5.3, not current main.** The ClickBench
  `install` script builds the 1.5.3 tag from source (`CBDB_VERSION=1.5.3`)
  — a release that predates this tree's PAX and everything since. Current
  main could be noticeably better or worse; re-baselining is the first step
  of Phase 0 (part 5) and of workstream B.
- The published setup's concrete shape (from its `install`,
  `gpinitsystem_config`, `create.sql`): a privileged Rocky 9 Docker
  container on a bridge network on the c8g.metal-48xl host (192 vCPU);
  **14 primaries, all under `/data0/primary` on one disk, no mirrors**;
  **no gpconfig tuning at all** — `statement_mem`, `gp_vmem_protect_limit`,
  `work_mem` at defaults, and `enable_parallel` off (its default,
  `guc_gp.c:151`); plus a btree index on
  `(CounterID, EventDate, UserID, EventTime, WatchID)` that no ClickBench
  query can use (pure load-time cost). 14 segments on 192 cores makes the
  parallelism item first-order (Phase 0 part 4). Fixing the setup is
  workstream B (section 7).
- The pre-Phase-0 expectation that PAX loses to AOCO and AO row on
  `count(*)` was not reproduced on the optimized local build: SF10 PAX and
  AOCO are tied at about 1.0s, and both are about 4x faster than AO row.
  PAX has more per-row storage glue in the profile, while decompression is
  minor. See the [Phase 0 report](vectorized-pax/phase0/laptop/REPORT.md).
  Section 2.1 documents the code path as orientation for that profile.
- ClickBench validates results exactly (`check` script). All ClickBench
  `avg`/`sum` inputs are integer types, so exact, order-independent results
  are achievable; float summation order does not affect the score.
- Worst ClickBench queries for Cloudberry today: q23/q24 (~18s/51s cold),
  q28 (~28s), q32–q34 (~8–13s).

### 2.1 The `count(*)` code path, as written

Facts from reading the code, for orientation during profiling. No claims
about which of these costs what — that is what the profile is for.

Per row, PAX (`SELECT count(*) FROM pax_table`, no WHERE):

1. `PaxScanDesc::GetNextSlot` (`pax_scanner.cc:406`) — two
   `MemoryContextSwitchTo` per row.
2. `TableReader::ReadTuple` (`pax.cc:361`) — `ExecClearTuple`,
   `SetBlockNumber` (ctid), `ExecStoreVirtualTuple` per row.
3. `OrcReader::ReadTuple` (`orc_reader.cc:202`) — group bookkeeping; on
   first touch of a group, `ReadGroup` eagerly decodes the projected column
   (decompression included) into `PaxColumns`; per-row `SetTupleOffset`.
4. `OrcGroup::ReadTuple` (`orc_group.cc:95`) — per-row visibility-bitmap
   test (when the micro-partition has deletes), then `GetColumnDatum` — a
   virtual `PaxColumn::GetDatum` call per datum, with a per-row null-bitmap
   test.
5. Above the scan, `Agg` dispatches `int8inc` per row — identical for every
   storage format, so not a source of the PAX-vs-AO difference.

For `count(*)` with no target list, the column scanned is chosen by
`ChooseCheapColumn` (`pax_scanner.cc:57`) by **type width** (`attlen`), not
by on-disk size.

For comparison:

- **AO row** (`appendonlyam.c:910-987`): plain C; returns the stored
  memtuple without deforming it at all.
- **AOCO**: picks its count(*) anchor column by **on-disk size**
  (`get_anchor_col`, `aocsam.c:3830`), per-file segment info.
- PAX additionally keeps per-file metadata (catalog entries + ORC footer)
  read at micro-partition open (`micro_partition_iterator.cc`), and a
  visibility bitmap loaded per file with deletes.

Also relevant to any measurement: with `--enable-cassert`, PAX is compiled
at `-O0` with `ENABLE_DEBUG` (`CMakeLists.txt:64-76`), so profiling must be
done on an optimized build or the numbers describe a configuration nobody
runs.

### 2.2 How ClickBench scores (verified against the methodology)

From the [ClickBench README](https://github.com/ClickHouse/ClickBench/blob/main/README.md):

- Each query runs 3 times. **Hot** = min of runs 2–3. **Cold** = run 1 with
  page cache dropped and the database restarted (submissions that don't
  restart must carry a `no-cold` tag and are treated as "lukewarm").
- Per-query ratio: `(10ms + t) / (10ms + t_best)`, where `t_best` is the
  best time for that query across all published systems. Missing query →
  penalty (2x the entry's slowest query, min 300s).
- Cold and Hot scores: **geometric mean** of the 43 ratios.
- **Combined = weighted geometric mean: load time 10%, data size 10%,
  cold runtime 20%, hot runtime 60%.**
- Result caches disallowed; back-to-back client-server time is measured
  (result formatting tricks disallowed).

Consequences that drive this plan:

1. **Geomean math.** If phases 1–2 bring the ~7 ungrouped-aggregate queries
   to parity and the other 36 stay at 15x, Combined-hot ≈ `15^(36/43)` ≈
   **9.7x**. count/avg are the vehicle; the 2x target is won or lost in
   GROUP BY on strings, top-k sorts and LIKE (phases 3–5).
2. **The 10ms floor caps fast queries.** If our fixed per-query cost
   (planning + dispatch + gang creation + interconnect setup + fresh-backend
   warmup) is 30–50ms while ClickHouse answers q0 in ~1ms, the q0 ratio is
   stuck at ~(40+10)/(1+10) ≈ **4.5x** no matter how fast the scan is.
   Phase 0 must measure this fixed cost (`SELECT 1`, empty-table query) —
   it may need its own workstream (gang caching, lighter dispatch, planner
   choice for trivial queries).
3. **Load time and data size carry 20% of Combined.** PAX load speed and
   compression ratio are part of the goal, measured in Phase 0 / B0, not an
   afterthought.
4. **Cold runs carry 20%.** With the page cache dropped, decompression and
   I/O dominate — argues for decoding directly into Arrow buffers and for
   keeping PAX encodings (dictionary) readable without full decode.

## 3. What already exists in this tree

From code inspection (details and line refs in
[plans/pax-arrow-student-task.md](pax-arrow-student-task.md)):

| Fact | Where |
| --- | --- |
| PAX scan returns **one slot per row** through ~4 indirect C++ calls per row, with a `CBDB_TRY` block and two memory-context switches per row | `pax_access_handle.cc` → `pax_scanner.cc` → `pax.cc` → `orc_reader.cc` → `orc_group.cc` |
| ~4,600 lines of **Arrow batch reading already exist**: `VecAdapter`, `PaxVecReader`, group → `arrow::RecordBatch`, incl. deletes via visibility bitmap, numeric/text handling | `contrib/pax_storage/src/cpp/storage/vec/` |
| ...but it is **dead code here**: gated by `VEC_BUILD`, which needs `USE_VECTORIZATION` and an out-of-tree `../vectorization` project that is not in Apache Cloudberry | `contrib/pax_storage/CMakeLists.txt:100-113` |
| Group row counts exist in every file footer, never used by scans; per-file tuple counts in catalog | `micro_partition_iterator.cc`, `orc_format_reader.cc` |
| The table AM already has a Cloudberry-specific column-extraction scan entry point (`scan_begin_extractcolumns`), used today by AOCO to skip unneeded columns | `src/include/access/tableam.h:389` |
| pax is loaded via `shared_preload_libraries` and has `_PG_init` — a natural place to register planner/executor hooks and GUCs | `pax_access_handle.cc:1206` |
| PAX implements the parallel-scan AM hooks (`parallelscan_estimate/initialize`, block-based `ParallelBlockTableScanDesc`, like AO) — whether the planner actually uses them on segments is a Phase 0 check | `pax_access_handle.cc:455-473,738` |
| **ORCA plans PAX natively** (`PAX_AM_OID → ErelstoragePAX`), no planner fallback expected — confirm in Phase 0 | `gpopt/translate/CTranslatorRelcacheToDXL.cpp:2613` |
| Partial aggregates with `internal` transition state are **serialized by the Agg node itself** (`aggserialfn`) and travel over Motion as `bytea` | `nodeAgg.c:1148,1204`, `prepagg.c:275` |
| `avg(int8)`/`sum(int8)` accumulate in **`Int128AggState {calcSumX2, N, sumX, sumX2}`** on int128 platforms (numeric fallback otherwise) — not a numeric datum | `numeric.c:5512` |
| The vectorized-execution discussion found that once execution is vectorized, **most CPU time goes into reading PAX** (~half of TPC-H Q1, ~¾ of Q19) | [#2267](https://github.com/apache/cloudberry/discussions/2267) |
| **datalake_fdw already has the Arrow kit**: a vmem-tracked `arrow::MemoryPool` (`DlArrowMemoryPool`), a C-ABI batch reader (`FormatReader.next_batch` → `ArrowArray`/`ArrowSchema`, implemented for Parquet), pure-C Arrow→Datum decoding (`dl_arrow_decode_check`/`dl_arrow_decode_value`), and C++ exception containment at the ABI (`DL_ABI_GUARD`) | `contrib/datalake_fdw/src/format/` |
| **libarrow/parquet integrate as an opt-in dependency**: required only with `--enable-datalake-fdw`, which defaults to **no** — an established *optional*-dependency pattern, not a tree-wide one. Vectorized execution follows the same pattern (5.1) | `configure.ac:1094`, `contrib/datalake_fdw/Makefile:99` |

## 4. Design principles

1. **Operator-level replacement, not engine replacement.** We swap specific
   plan operations for vectorized ones. Motions, final aggregates, sort,
   limit, the coordinator — stock Cloudberry.
2. **Arrow regions, not source-specific patterns.** Every plan node is
   either *Arrow-capable* (has a vectorized implementation and Arrow inputs)
   or not. The rewrite marks batch-capable scans as Arrow sources, grows
   the region upward greedily, and stops at the first node without a
   vectorized implementation — **that node is the Datum boundary**. PAX and
   datalake_fdw are just two entries in the source table; new sources and
   new operators extend the same mechanism (5.3).
3. **Arrow is the in-flight format.** Between our operators, data moves as
   Arrow arrays (zero-copy views where possible). No per-row
   `TupleTableSlot` inside the pipeline.
4. **Datum conversion happens once, at the boundary.** The pipeline emits
   exactly the tuples the subtree it replaced would emit (same tupdesc,
   same partial-aggregate transition values, serialized the same way), so
   all plan nodes above it run unmodified.
5. **Bit-identical results.** Same errors, same SQLSTATEs, same aggregate
   semantics as the row path. Validated by running every query both ways.
6. **No PAX file-format changes.** Reading existing encodings (e.g.
   dictionary codes for string keys, phase 4) is not a format change; PAX
   has DICTIONARY in the format (`pax.proto:39`). If profiling shows the
   format itself is the bottleneck, that is a separate project.
7. **GUC-gated, observable.** `vec_exec.mode = off | explain | on`; `EXPLAIN`
   shows each Arrow region, the boundary, and why unmatched nodes stayed
   stock (5.3).

## 5. Architecture

The plan tree is partitioned into **Arrow regions**: maximal subtrees whose
every node has a vectorized implementation, rooted at a batch-capable scan.
Inside a region, data moves as Arrow batches. At the region's top edge — the
first stock node — the boundary converts Arrow to `Datum`/tuples, and
everything above is stock Cloudberry.

```
QD (coordinator)                          QE (segment), per slice
----------------                          --------------------------
Agg (final)          <- stock             stock nodes above  <- boundary
  Gather/Redistribute                     ─────────────────────────────
  Motion               <- stock           CustomScan "VecRegion" (one per
                                          region), the Arrow pipeline:
                                          ┌──────────────────────────────┐
                                          │ VecScan(source)              │
                                          │   source ∈ {pax, datalake,   │
                                          │              future: motion} │
                                          │   [VecFilter]   (phase 3)    │
                                          │   [VecProject]  (as needed)  │
                                          │   [VecAgg partial, grouped   │
                                          │    or not]    (phases 2/4)   │
                                          └──────────────────────────────┘
                                          boundary: dl_arrow_decode,
                                          Arrow batch → TupleTableSlot
```

### 5.1 Storage: pluggable batch sources, reusing datalake_fdw's Arrow kit

The pipeline's input is **a stream of Arrow batches from a pluggable
source**, not specifically PAX. Two sources:

- **PAX** (new code, the ClickBench path): `contrib/pax_storage/src/cpp/vec_exec/`
  (working name). Revive the group→batch reading of `storage/vec/` in the
  Apache tree: remove the dependency on the out-of-tree `../vectorization`
  project. One batch = one ORC group. Deletes applied via the visibility
  bitmap; MVCC via the scan's snapshot, exactly as the row scanner does.
- **datalake_fdw** (exists): its `FormatReader.next_batch` already returns
  `ArrowArray`/`ArrowSchema` per batch for Parquet (and is the extension
  point for other formats). The same vectorized pipeline then accelerates
  data-lake scans too — and gives the pipeline a second, independent source
  for fuzzing and validation.

**Code reuse, not parallel invention.** datalake_fdw already solved most of
what section 9 used to list as open risk:

- `DlArrowMemoryPool` (`arrow_memory_pool.cpp`): every Arrow allocation
  reserved with the vmem tracker, so `statement_mem` and
  `gp_vmem_protect_limit` see Arrow's buffers. Constraint it documents: the
  vmem tracker is not thread-safe — Arrow thread pools stay off, and this
  pool is backend-thread-only (matters for phase-6 threading).
- `arrow_decode.c`: pure-C Arrow C Data Interface → `Datum` conversion,
  with the schema check done once per column per batch — this **is** the
  Datum-boundary deform loop for the scan-only match (5.3); we reuse it
  instead of writing our own.
- `DL_ABI_GUARD`: the C++-exception containment pattern at the ABI
  boundary.

Placement decision (phase 1, small preparatory PR): the memory pool, the
decode module and the ABI guard become a **small static library**
(`gpcontrib/arrow_kit`; alternative `contrib/arrow_common`) that both
extensions link, built **only when Arrow is found**. Vectorized execution
gets its own configure option (e.g. `--enable-vec-exec`) that requires
Arrow — the same opt-in pattern as `--enable-datalake-fdw` (default no,
`configure.ac:1094`). **Not `src/common/`**: that is C code shared by
backend and frontend programs; Arrow C++ there would make the whole core
build depend on it. Without Arrow, PAX must still build and run its row
path unchanged, and datalake_fdw's behavior is unchanged.

**Arrow dependency: default to the system Arrow C++** (pkg-config), which
the tree already integrates as an opt-in dependency for datalake_fdw — one
Arrow, one memory-pool story, one set of type mappings. nanoarrow remains
the fallback if packaging ever objects; Phase 0 records build-time and
binary-size numbers so the choice is re-visitable with data.

Batch-source API shape (per source): `open(relation/scan, snapshot, column
list, qual?)` → `next_batch() → {ArrowSchema, ArrowArray}` → `close()`.
- Empty column list is a first-class case: a batch that carries only a row
  count — this is `count(*)` without touching column data (see 6.1).
- Per-batch work replaces per-row work: one error-context entry (CBDB_TRY /
  `DL_ABI_GUARD`) and one memory-context switch per batch, tight loops
  inside.
- **Designed for late materialization from the start**: batches carry a row
  identifier (for PAX: micro-partition block number + row offset), and the
  API has a `fetch(rowids) → batch` entry point reading only requested
  columns for requested rows. Phase 5's top-k depends on it; adding it
  later would break the ABI. (datalake source: rowid = file + row-group +
  offset; parquet supports exactly this.) **Rowid validity must hold under
  the query snapshot across micro-partition reorganization** (PAX
  vacuum/cluster/merge), not only for plain reads — verify in phase 1; if a
  reorg can move rows within a snapshot, rowids need a reorg-safe component
  or `fetch` must re-check visibility.

**Group-level filtering (depends on PR #2359).** The batch scan must not
decode groups it can skip. PAX already has the machinery: per-group min/max
statistics (sparse filter) and the `MicroPartitionRowFilterReader` that
applies `PaxFilter`s before rows are materialized. ClickBench's selective
queries (q37–q42: `CounterID = 62 AND EventDate BETWEEN ...`) are exactly
the shape where whole ORC groups can be skipped before decompression — and
with `hits` loaded sorted by `CounterID, EventDate`, min/max group skipping
is the cheapest large win in the benchmark.

[PR #2359 "Adaptive bloom probing"](https://github.com/apache/cloudberry/pull/2359)
makes this path effective and we want it merged (or its PAX parts rebased
into our branch) before/along phase 3:

- bloom runtime filters are probed **before** ordinary quals, and filters
  are ordered by reject rate — cheap wins first;
- a filter that rejects nothing in its first 1024 probes is disabled;
- fixes wrong int4 hashing in PAX bloom filters — without it the filters
  silently pass everything;
- touches `pax_scanner.cc`, `pax_row_filter`, `micro_partition_row_filter_reader`,
  `orc_group.cc` — the same files our batch API builds on, so merge order
  matters (risk 8).

Design rule: the batch API takes the scan's filter set and applies it at
group granularity (skip whole group) and then at batch granularity
(selection vector over the decoded batch), reusing `PaxFilter` evaluation —
vectorized qual evaluation (phase 3) then replaces the per-row filter
loop with the same Arrow kernels the aggregates use.

### 5.2 Vectorized kernels

Plain C++ functions over Arrow arrays, one per aggregate/type family:

- `count(*)`: sum of batch row counts (minus nulls for `count(col)`).
- `sum(int2/int4)` → int8 accumulator with overflow check → same error as
  row path on overflow; `sum(int8)`/`avg(int8)` → int128 (`Int128AggState`
  semantics, `numeric.c:5512`), numeric fallback mirrored if `HAVE_INT128`
  is absent.
- `avg(int2/int4)`: int64 `{sum, count}`; `avg(float4/float8)`:
  `{count, sum, sum²}` in float8, same accumulation formula as
  `float8_accum`.
- `min`/`max` on ints/dates: branchless compare loops.

Kernels take `(const ArrowArray *, len)` and return a small state struct;
merging a state into the partial result is O(1) per batch. No per-row
function pointers, no per-row memory context switches.

### 5.3 Plan integration: mark, grow, convert — the Arrow region rewrite

Why not planner path hooks (`set_rel_pathlist_hook` etc.): they are only
called by the Postgres planner; **GPORCA ignores them**, and Cloudberry
defaults to ORCA. The datafusion extension solved this by inspecting the
*finished plan tree*, which is planner-agnostic. We do the same, as a
three-rule rewrite over the finished tree:

- **Rule 1 — mark sources.** A scan node on a batch-capable source is
  marked *Arrow-producing*. The source table today: PAX relations
  (`SeqScan`), datalake_fdw (iceberg AM scan; foreign scan with a
  batch-capable `FormatReader`). The table is open-ended by design: an
  Arrow-carrying Motion between two vectorized regions (the datafusion
  extension's batch motions and `docs/wire.md` are the reference), a
  `Values` scan, etc. — each new source is one more entry, not a redesign.
- **Rule 2 — grow upward.** A node whose children are all Arrow-producing
  and which has a vectorized implementation is rewritten as that
  implementation and is itself marked Arrow-producing. The capability
  table today (each entry lands in its phase): `VecFilter` (supported
  quals, phase 3), `VecProject` (supported expressions), `VecAgg`
  (partial aggregate, grouped or ungrouped, supported functions — phases
  2/4). A no-op `Result` node (projection-only, which ORCA often inserts
  between Agg and scan) is transparent to the walk.
- **Rule 3 — convert at the boundary.** The first node upward that fails
  rule 2 is the **Datum boundary**: the Arrow region ends there, its
  batches are converted to `TupleTableSlot`s (`dl_arrow_decode`), and the
  stock node above consumes tuples as usual. The conversion point is
  explicit and singular — inside a region there is no per-row slot work at
  all.

**Execution mechanism: one region = one CustomScan.** The region is
executed as a single CustomScan node (`VecRegion`) containing the operator
pipeline, rather than as separate plan nodes passing Arrow between them —
the executor's inter-node interface is `TupleTableSlot`, and threading
batches through it (batch slots) buys nothing but plumbing. The region's
output at the boundary is exactly the tuples the replaced subtree would
have emitted (5.4). A CustomScan keeps everything inside the extension:
`RegisterCustomScanMethods` in `_PG_init`, no new core node types.

**The minimal region is the scan alone**: VecScan + boundary, any stock
nodes above. This already removes the per-row chain of 2.1 for *every*
query over a batch source — including query shapes we never vectorize — so
the batch scan pays off in phase 1, not only when an aggregate matches. At
the boundary, batch-to-slot deformation is one tight loop per batch
(`dl_arrow_decode_check` once per column, then per-value reads) — the same
deform work AOCO does, minus the rest of the 2.1 chain.

**Unvectorized quals and projection stay stock at the boundary.** Until
phase 3, a scan qual the region doesn't understand is re-attached as a
stock qual evaluated per row on boundary tuples; projection above the
region likewise. Correct by construction, just not accelerated — and the
EXPLAIN boundary line says so.

**Runtime-filter pushdown must not be lost.** Replacing a SeqScan replaces
a `SeqScanState`, and things depend on it: core's hash-side pushdown
(`PushdownRuntimeFilter`, `nodeHash.c`) and Anser's consumer pushdown
(`AnserPushdownTarget`) both locate the `SeqScanState` and write bloom
filters into it. A region in place of the scan would silently drop both —
breaking the Anser/RPT work in this branch and PR #2359's adaptive probing.
Direction: the region **accepts** pushed runtime filters — applied per
batch as a selection, plus whole-group skipping from the filter's
bloom/min-max data (that is the phase-3 filter design). Until that lands,
the matcher refuses runtime-filter-target scans (below). This makes the
#2359 coordination (risk 8) a design dependency, not just a merge-order
issue.

**Refusal rules.** The matcher leaves a scan stock, with an EXPLAIN reason
(5.3 observability), when any of these holds:

- under `ModifyTable` or `LockRows` (UPDATE/DELETE/`FOR UPDATE`) — these
  need ctid and EvalPlanQual;
- parameterized scans and scans under a rescan (nested-loop inner sides) —
  until `ReScanCustomScan` is implemented and tested;
- system columns (`ctid`, `gp_segment_id`, `xmin`, ...) in the target list
  or quals;
- row-level-security quals on the relation;
- `DynamicSeqScan` (partitioned tables under ORCA);
- runtime-filter targets, until the region accepts pushed filters (above).

**The rewrite mechanics.** In `_PG_init` (pax is already in
`shared_preload_libraries`) we wrap `planner_hook`, calling the previous
hook / `standard_planner` — which covers both planners — and walk the
finished tree applying rules 1–3 bottom-up. Cost: reuse the replaced
subtree's cost — the rewrite never changes plan choice, only execution.

**GROUP BY fits the same shape**: a partial **VecHashAgg** operator emits
one row per group (the same partial transition values a stock partial
HashAgg emits); the Redistribute Motion and final Agg above the boundary
stay stock. Phase 4 adds a capability-table entry, not new plumbing.

**The plan must show it.** `EXPLAIN` renders each region and the boundary
explicitly — the vectorized operators as the node's identity, the
conversion as a property line, and (in `explain` mode) the reason every
candidate node was *not* vectorized:

```
 Aggregate  (cost=...)                                   -- stock, QD
   ->  Gather Motion 2:1  (slice1)                       -- stock
         ->  Vectorized Region  (cost=...)               -- CustomScan, QE
               Operators: VecScan(pax: hits) -> VecFilter(AdvEngineID <> 0)
                          -> VecAgg partial(count)
               Output: 1 tuple/segment; Arrow->tuple boundary here
```

With `vec_exec.mode = explain`, a plan that stayed stock says why, e.g.
`Vectorized: VecScan(pax: hits) matched; Filter (f_leak(x)) not
vectorizable — boundary at Filter`. GUC names use a `vec_exec.*` prefix
(not `pax.*`) since sources are not PAX-specific; final placement follows
where the code lands (phase 1).

### 5.4 The Datum boundary: partial-state compatibility

The replaced `Agg(partial)` would emit one row per group/segment containing
the aggregate **transition values**, with `internal`-typed states already
**serialized to `bytea` by the Agg node itself** (`aggserialfn`,
`nodeAgg.c:1148`; the Motion carries `bytea`). Our CustomScan must emit
byte-for-byte the same datums, because the Motion and final `Agg` above it
are stock code:

| Aggregate | Partial transition value we must emit |
| --- | --- |
| `count(*)` / `count(col)` | `int8` |
| `avg(int2/int4)` | `int8[2] {sum, count}` |
| `avg(int8)`, `sum(int8)` — **`HAVE_INT128` builds** | **`Int128AggState`** (`numeric.c:5512`) built locally, then passed through the stock `int8_avg_serialize` / `int8_sum_serialize` — we call the stock serialize function on the state we built, and emit the same `bytea` the partial Agg would |
| `avg(int8)`, `sum(int8)` — non-int128 builds | numeric accumulator state, serialized differently — the parity tests must cover the build configuration actually shipped |
| `avg(float4/float8)` | `float8[3] {count, sum, sum²}` |
| `sum(int2/int4)` | `int8` |
| `min`/`max` (int, date, ...) | plain value of the input type — no serialization |

Building and serializing these datums is O(1) per group/segment — the
conversion cost the whole design pays is negligible by construction. The
same rule generalizes: for any future aggregate with an `internal`
transition type, build the state, call the stock serialize function.

### 5.5 Pluggable kernel engines: native first, Velox/DataFusion later

The kernel layer (5.2) sits behind a narrow C++ ABI so that different
execution engines can be swapped in later without touching the rest:

```
VecScan → Arrow batches → [ kernel engine ] → partial transition values
                            ├─ native (hand-written kernels, 5.2) — default
                            ├─ Velox      (experiment, after phase 4)
                            └─ DataFusion (experiment, after phase 4)
```

ABI shape: `open(agg spec: function oids + arg types, partial-mode)` →
`push(const ArrowArray **, len)` per batch → `finish() → partial transition
values` (the datums of 5.4). Single-threaded, caller-owned memory context,
no executor knowledge inside the engine. GUC `vec_exec.engine`,
default `native`.

The **engine bake-off is deferred until after phase 4**: count/avg cannot
distinguish engines (they measure startup overhead), and building Velox
(folly/boost/glog/protobuf superbuild, Linux-first) is weeks of work that
should only be spent once there is a vectorized GROUP BY worth comparing.
When it happens: same table, same VecScan feed, GUC as the only variable;
measure end-to-end time, per-segment rows/s, peak memory; single-threaded
per segment for all engines; engine init inside the measured region.
Decision criteria: group-by/string performance, dependency and packaging
cost under Apache distribution rules, build/maintenance burden, threading
story. Velox stays behind a build flag (`USE_VELOX=ON`), never a hard
dependency of pax. For DataFusion, the cheapest first look is its existing
slice-level harness (cloudberry-datafusion), accepting the methodology gap;
a fair operator-level comparison needs a thin Rust crate exposing
DataFusion aggregates over a `RecordBatch` stream with a C ABI.

Phase 7 adds an optional, narrow Velox prototype over the existing Arrow-batch
ABI for compatible ungrouped aggregates. It is not the deferred group-by
bake-off: average and wide-integer sum are excluded where Velox's intermediate
state does not match PostgreSQL, and unsupported shapes use native execution as
a whole. See `plans/vectorized-pax/phase7/README.md` for the measured protocol
and references.

## 6. Walkthrough: the first two queries

### 6.1 `SELECT count(*) FROM hits` (ClickBench q0)

Plan today (per segment): `Agg(partial: count) → SeqScan(pax)` — every row
becomes a slot, `int8inc` called per row.

Three implementations, in the order they ship:

- **6.1a Scan-only vectorization (phase 1, first).** VecScan + Datum
  boundary, stock `Agg` above. No aggregate kernel yet — this measures the
  batch scan against AOCO directly and already removes the 2.1 per-row
  chain. It is also the fallback for every query shape we never vectorize.
- **6.1b Vectorized scan count (the general path, works with WHERE later).**
  Read the cheapest single column (on-disk size, like AOCO's
  `get_anchor_col`), or zero columns; count batch lengths through the
  selection vector.
- **6.1c Metadata count (fast path, no WHERE) — conditional.** PAX knows
  each ORC group's row count (footer) and each micro-partition's visibility.
  Per segment: for every micro-partition visible under the query snapshot,
  add `Σ group row counts − deleted bits in the visibility map`. **No
  column data is read at all** — how ClickHouse answers q0. But it helps
  **only q0**, and only if Phase 0 shows the fixed per-query cost is small:
  with a 30–50ms fixed cost, saving single-digit milliseconds sits below
  the 10ms scoring floor and changes the ratio by little (2.2). Build it
  only if Phase 0 justifies it; correctness is the whole game (must equal
  the plain scan under concurrent insert/delete/abort/vacuum → isolation
  tests come *before* the optimization is enabled).

Note (2.2): even at 1ms server time, the per-query ratio is floored by the
10ms constant and our fixed per-query cost — q0's score is capped near
~(fixed+10)/(1+10). Phase 0 measures the fixed cost.

### 6.2 `SELECT avg(UserID) FROM hits` (q3) and `SELECT sum(AdvEngineID), count(*), avg(ResolutionWidth)` (q2)

- Rewrite matches the chain `Agg(partial) → SeqScan(pax)`; CustomScan opens
  a batch scan on exactly the referenced columns (untouched columns are
  never decompressed).
- Per batch: `avg(int8)` kernel accumulates into `Int128AggState`-equivalent
  (int128 sum + count); `avg(int4)` into int64-with-overflow-check
  (matching `int4_avg_accum` semantics); `sum(int2)` similarly.
- At end of scan: build the partial transition datums and serialize through
  the stock functions where the type is `internal` (5.4), return one slot.
  Gather + final `Agg` (stock) combine per-segment partials and produce the
  final `numeric` — identical to today.

### 6.3 What stays on the row path initially

`WHERE` with anything but supported predicates, `count(distinct)`,
`GROUP BY`, expressions — the matcher stops at the longest supported chain,
the rest runs stock above the boundary. Each later phase lengthens the
chain.

## 7. Phasing and verification

- **Phase 0 — measure and profile. Blocking; no implementation, no fix
  proposals.** Keep all artifacts (raw `perf` data, **flame graphs**, run
  scripts, numbers) in a `plans/vectorized-pax/phase0/` directory with a
  conclusion report. Parts:
  1. *The `count(*)` gap.* Same data (TPC-H `lineitem` SF10/SF100 and a
     ClickBench `hits` subset) in four tables: heap, AO row, AOCO, PAX.
     `SELECT count(*)` on each, optimized build (no `--enable-cassert`),
     ≥ 5 runs, first discarded, median and min–max. `perf record -g` on one
     segment backend for the PAX and AOCO runs; **flame graph for the PAX
     count(*)**; sample split into: column decode/decompression, per-row
     scan glue (2.1), executor/agg. Record: micro-partitions per table,
     compression codec in effect, which column each format chose, and
     **which encoding the `hits` string columns actually get** (PAX has
     DICTIONARY in the format, `pax.proto:39` — whether it is chosen by
     default decides how big the phase-4 dictionary work is, and whether it
     conflicts with principle 6 at all).
  2. *Planner comparison.* Run the same queries under the Postgres planner
     and ORCA: capture plan shapes (3-stage aggregates? `Result` nodes?) and
     **planning time separately** (EXPLAIN ANALYZE overhead aside, use
     `log_planner_time`-style measurement or trace) — some of the gap may be
     plan shape, some planning time. Confirm ORCA plans PAX natively in
     practice (no fallback notice).
  3. *Fixed per-query cost.* Measure `SELECT 1` and a query over an empty
     PAX table, end to end from a client, under both planners: this is the
     planning + dispatch + gang + interconnect floor that caps fast queries
     (2.2). The harness's `query` script starts a fresh psql per run and
     times with `\timing` — connection setup itself is outside the window,
     but **every timed run is the first statement of a new coordinator
     session**, so inside the window it pays: creating the reader gangs
     (~14 segment processes forked and authenticated, plus interconnect
     setup) and cold catalog/relation caches on the coordinator and every
     segment. Measure **first query in a new session vs second query in
     the same session** separately, with gang-creation time on its own
     line (`log_dispatch_stats` or timing the gang setup path). A session
     pooler (e.g. Odyssey) keeps the coordinator backend alive between
     runs together with its cached idle gangs (`gp_cached_gang_threshold`)
     and may remove part of this cost. Phase 7 measured direct and Odyssey
     session-pooled full suites on the local subset: hot totals changed by
     -5% to +1%, with no systematic improvement, so this hypothesis is not
     confirmed. The published full-scale setup still needs its own matched
     measurement. Whether ClickBench accepts a pooler (as a tuned entry, B2)
     is a rules question for the maintainers, not a technical one; cheaper
     gang creation remains a separate workstream item.
  4. *Parallelism inventory.* The published setup runs **14 primaries on a
     192-vCPU host** (section 2) — ClickHouse uses all of them, we use
     `segments × 1` process. Does a parallel seqscan on PAX actually happen
     (the AM hooks exist, `pax_access_handle.cc:738` — verify with EXPLAIN
     and by observation), and can aggregation run in parallel workers?
     Note the gates: **`enable_parallel` defaults to off** (`guc_gp.c:151`)
     — audit it next to the segment count in B0, and measure whether
     enabling it helps at all on segments. If parallel query is a dead end,
     the lever is segments-per-host (workstream B2) and/or intra-segment
     threads later.
  5. *ClickBench baseline — re-baseline first, then one variable at a
     time.* The published 15x is **Cloudberry 1.5.3** (section 2), not this
     tree. So: **(a) re-baseline** — current main, AOCO exactly as
     published, same machine class; that number, better or worse, is the
     real starting point. **(b) Then change one variable at a time**: PAX
     table (fork of `create.sql`), segment count, tuning — each step gets
     its own numbers, or we cannot attribute anything. For each
     configuration: confirm the ratio vs the published ClickHouse numbers,
     run `perf record -g` on q0–q7, and **measure load time and data
     size** — they carry 20% of Combined (2.2). Do one cold-run pass
     (page cache dropped) on q0–q7 to see the decompression/I/O floor.
  Deliverable: a report — numbers, flame graphs, ranked cause list
  **derived from the profile, not from code reading**. Everything after
  Phase 0 (phase 1+ scope, whether a row-path quick fix is worth doing, the
  parallelism lever) is chosen from that report. Phase 0 also records Arrow
  build-time/binary-size numbers so the 5.1 dependency default (system
  Arrow C++, shared with datalake_fdw) stays re-visitable with data. If the
  profile contradicts this document, the profile wins.
- **Phase 1 — the batch scan and scan-only match.** Build the shared Arrow
  kit as a static library (5.1 placement: `gpcontrib/arrow_kit`, built only
  when Arrow is found; datalake_fdw behavior unchanged). **Define the batch
  source interface (5.1) and design it on paper against both
  implementations — PAX and datalake_fdw — but implement only PAX**;
  landing the datalake source now would add the ForeignScan/iceberg-AM path
  and the optional-build question before the PAX path is measured. Batch
  read API (5.1) for PAX with the CustomScan/planner-hook machinery (5.3),
  minimal match = scan alone (6.1a) — every PAX query benefits, and scan
  speed vs AOCO is directly measurable. Then vectorized count (6.1b);
  metadata count (6.1c) only if Phase 0 shows the fixed per-query cost is
  small enough for it to matter. Verification: both-way result equality;
  isolation tests (concurrent insert/delete/abort/vacuum) if 6.1c ships;
  q0/q1 timing.
- **Phase 2 — `avg`/`sum`/`min`/`max` without `GROUP BY`, and the second
  source.** Kernels of 5.2, partial-state emission of 5.4, VecAgg operator
  (ungrouped). Covers ClickBench q0, q2, q3, q6 (q1 has a `WHERE` — it
  waits for phase 3). The kernel-engine ABI of 5.5 is defined here,
  `native` backend only. **Land the datalake_fdw source** through the
  phase-1 interface, now that the PAX path is measured — it proves the
  interface is real and not PAX-shaped, and gives fuzzing a second,
  independent source. Verification: fuzz script running random agg queries
  over random PAX tables with `vec_exec.mode` off vs on, diffing results;
  plus a parquet table fuzzed against the row path.
- **Phase 3 — vectorized `WHERE` and group skipping.** Comparison
  predicates, `<>`, `IN`, `LIKE '%str%'` as a VecFilter operator producing
  selection vectors consumed by the same agg kernels. Rebase onto (or
  merge) the PAX parts of **PR #2359** first, and add min/max **group
  skipping** for `EventDate`/`CounterID` (q37–q42) — with `hits` sorted by
  `CounterID, EventDate`, the cheapest large win in the benchmark. Covers
  q1, q20–q22, q37–q42.
- **Phase 4 — vectorized `GROUP BY`.** VecHashAgg operator: hash table
  keyed on Arrow columns, per-group agg states, spilling under `work_mem`,
  string keys. **Gets its own design document before implementation**
  (hash table layout, spill, string handling). Decision point: aggregate on
  **dictionary codes** for string keys without decoding (how ClickHouse
  wins q13/q14, q27/q28, q32–q34) — requires reading PAX dictionary
  encodings as-is (relates to the cold-run finding of 2.2). Covers q7–q19,
  q27–q36. **After this phase: the engine bake-off of 5.5** (Velox /
  DataFusion vs native on real group-by workloads).
- **Phase 5 — top-k with late materialization (q23–q26, the worst today at
  18–51s).** `SELECT * ... ORDER BY x LIMIT 10` must read only the sort
  column, pick the 10 winning row identifiers, then fetch the other ~100
  columns for those rows via the `fetch(rowids)` API of 5.1. Separate
  design note before implementation (sort column scan + bounded top-k heap
  + rowid fetch, and how it composes with the stock Sort/Limit above).
- **Phase 6 — the rest.** `count(distinct)` (q4/q5), expression kernels
  (`length`, `date_trunc`, `regexp_replace`), sort improvements, and the
  parallelism lever chosen in Phase 0 (segments-per-host, or intra-segment
  threads for VecScan/VecAgg).
- **Phase 7 — pooled testing, statistics, and a narrow Velox experiment.**
  Measure direct versus Odyssey connections, evaluate PAX min/max and Bloom
  options, and compare compatible ungrouped native/Velox aggregates over the
  same Arrow batches. Keep the Phase 6 narrow-plan eligibility contract.

Every phase ships behind `vec_exec.mode` with: identical-results proof,
ClickBench timing delta, and no regression in the existing pax regression
suite.

### Workstream B — fix the ClickBench Cloudberry setup

Independent of the phases above, run in parallel; results feed back into
phase planning.

- **B0 — audit the current setup.** The published config (facts in
  section 2): Cloudberry 1.5.3, AOCO, 14 primaries on one disk, no
  mirrors, privileged Docker on a bridge network, every GUC at its default
  (`enable_parallel` off, `guc_gp.c:151`), a btree index no query uses.
  Quantify what each choice costs on our hardware (the Phase 0 harness
  doubles for this), **including load time and data size** (20% of
  Combined).
- **B1 — upgrade the published version (nearly free, do first).** Rerun
  the as-published setup — same AOCO schema, 14 segments, defaults — on
  **current main**, and submit it as an updated untuned result. The 15x on
  the scoreboard describes 1.5.3; this corrects the record before any of
  our work lands and gives Phase 0 its true baseline.
- **B2 — the tuned entry (separate submission, not replacing the
  original).** ClickBench allows tuned setups as their own entries
  (`tuned=yes` / a `cloudberry-tuned` directory) — we create our own tuned
  submission alongside the vanilla one. Contents, each justified by a
  Phase 0 measurement: corrected `create.sql` (no useless index);
  **segments per host chosen to use the 192 cores**; `gpconfig` tuning
  (`statement_mem`, `gp_vmem_protect_limit`, `work_mem`);
  `enable_parallel` if part 4 shows it helps; and an **Odyssey session
  pooler** (keeps coordinator backends and their cached gangs alive —
  phase 0 part 3 sizes the win) **if the maintainers accept it — a rules
  question to ask them, not a technical one**. If pooling is rejected,
  cheaper gang creation becomes a workstream item of its own.
- **B3 — the real submission.** Once phases 1–3 land, rerun the full
  benchmark with PAX + `vec_exec.mode = on` on equivalent hardware and open
  a PR against
  [ClickHouse/ClickBench](https://github.com/ClickHouse/ClickBench). The
  `check` script must pass — this is the external, exact-match validation
  of everything we build. Follow the cold-run rules (restart + page-cache
  drop, or carry the `no-cold` tag).
- Note: ClickBench maintainers review and may rerun submissions on their
  own hardware; numbers we publish must be reproducible from the repo
  scripts alone.

## 8. Sizing the goal

Combined is a weighted geometric mean — hot 60%, cold 20%, load time 10%,
data size 10% — over per-query ratios with a 10ms floor (2.2). A calculator
lives at
[plans/vectorized-pax/phase0/combined_score.py](vectorized-pax/phase0/combined_score.py):
per-query ratios plus load and size in, Combined out. **Re-run it with
measured ratios after every phase.** What it shows:

- Phases 1–2 fully winning their ~7 queries and nothing else: hot
  `15^(36/43)` ≈ **9.7x**. Necessary, not sufficient.
- 15 queries at 2x with the remaining 28 at 3x: hot ≈ **2.6x** — still not
  enough. ≤ 2x hot needs **nearly all queries at ~2x**, with a few under
  1.5x to pay for the stragglers (e.g. 38@2x, 2@1.3x, 3@4x → hot 2.06x).
  Phases 3–4 decide the goal; the string group-bys (q13/q14, q27/q28,
  q32–q34) are the hardest of those — dictionary-coded aggregation is
  likely required, hence the explicit phase-4 decision point.
- Combined ≤ 2x also needs **load time and data size each ≤ ~2x**: uniform
  2x everywhere (queries, load, size) gives exactly 2.00; with load/size at
  1.5x, the uniform query budget relaxes to 2.15x (`--solve`). PAX+zstd
  should beat the AOCO baseline on size; measure both in B0.
- q23–q26 (18–51s today) carry ~1/10 of the geomean weight between them;
  phase 5's late materialization is the difference between ratio ~50x and
  ~2x on those.
- The 10ms floor: any query whose best time is ~1–10ms caps at
  `(fixed+10)/(best+10)` — 4.5x at a 40ms fixed cost. **Fixed per-query
  cost is a first-class workstream**, not an optimization detail: at 40ms
  fixed, even a perfect engine cannot reach 2x on the fast queries. The
  floor also decides whether the metadata count is worth building at all —
  see 6.1.

## 9. Risks and open questions

1. **Arrow C++ inside a backend** — largely de-risked by reusing
   datalake_fdw's kit (5.1), which already enforces the three rules:
   - *Threads*: Arrow's CPU thread pool / `use_threads` stays off —
     already enforced in code for the parquet reader
     (`set_use_threads(false)` + `set_pre_buffer(false)`,
     `parquet_read.cpp:359`), and the memory pool documents why (the vmem
     tracker is not thread-safe).
   - *Memory*: every Arrow allocation goes through `DlArrowMemoryPool`
     (vmem-tracked). New code must use it too — one pool, one accounting
     story.
   - *Exceptions vs longjmp*: C++ exceptions never cross into PostgreSQL's
     error handling — the `DL_ABI_GUARD` pattern, and PAX's per-row
     `CBDB_TRY` moves to per-batch boundaries.
   Remaining open items: where the shared kit lives (5.1 placement
   decision), and the thread-confinement of the vmem-tracked pool, which
   constrains phase-6 intra-segment threading (worker threads will need
   either their own accounting or a pool hand-off — design then).
2. **Metadata `count(*)` correctness** under MVCC/vacuum — the riskiest
   correctness item; gated by isolation tests.
3. **Partial-state parity**: `Int128AggState` construction and stock
   serialize functions (5.4) must match the row path byte-for-byte; needs
   unit tests against the stock functions, per aggregate.
4. **ORCA vs Postgres planner**: ORCA plans PAX natively (confirmed in
   code, `CTranslatorRelcacheToDXL.cpp:2613`), but plan shapes differ —
   3-stage aggregates, no-op `Result` nodes between Agg and scan (treat as
   transparent in the matcher). Phase 0 confirms in practice; the matcher
   is tested under both `optimizer` settings.
5. **Fixed per-query overhead** (2.2): if Phase 0 shows 30–50ms of
   planning/dispatch/gang cost plus fresh-session warmup, phases 1–5 cannot
   reach 2x on fast queries alone — a separate workstream (gang caching,
   lighter dispatch, planner choice for trivial queries, or a session
   pooler as a tuned entry if the maintainers accept it — B2) gets scoped
   from the Phase 0 numbers.
6. **Parallelism**: ClickHouse uses all 192 cores of the target host on one
   query; the published setup runs 14 segments, one process each, and
   `enable_parallel` defaults to off. Whether PAX parallel scan works with
   the planner today is unknown (AM hooks exist); the segments-per-host and
   `enable_parallel` answers land in Phase 0 / B0 / B2. This may matter
   more than any kernel.
7. **Overflow/error parity**: kernels must reproduce row-path errors (int
   overflow, division by zero) with the same SQLSTATE.
8. **Coordination with PR #2359**: it rewrites the same PAX filter files
   our batch API touches — agree on merge order early; if it stalls, take
   its PAX hunks into our branch with attribution. Beyond merge order, its
   runtime filters (like core's `PushdownRuntimeFilter` and Anser's
   `AnserPushdownTarget`) target `SeqScanState`: the region must accept
   pushed filters, or refuse those scans — otherwise vectorization silently
   disables runtime filtering, including the Anser/RPT work in this branch
   (5.3).
9. **ClickBench acceptance**: setup changes and new results go through
   ClickBench PR review and their reruns; cold-run rules (restart +
   page-cache drop, or `no-cold` tag) apply. The 2x goal is defined against
   their published numbers, so leave margin.
10. **Velox as a dependency** (deferred experiment, 5.5): heavy transitive
    dependency stack, Linux-first, long builds. Behind a build flag, never
    required to build pax; the Apache-distribution question becomes real
    only if it wins the post-phase-4 bake-off, and is evaluated then, with
    data.

## 10. Alternatives considered

- **Whole-slice DataFusion engine** (cloudberry-datafusion): proven 6–9x on
  TPC-H, but replaces slices wholesale, adds a Rust toolchain, and its
  author maintains a fork of pax sources. Rejected per project direction —
  we want targeted operator replacement and in-tree PAX integration. Its
  `docs/ir.md`, fuzz tooling and PAX direct reader remain useful references,
  and DataFusion still enters as a kernel-engine candidate in the 5.5
  bake-off.
- **A plan-shape pattern per query class** (the v1 of this document):
  rejected — the matcher grows without end, and unmatched shapes get
  nothing. The pipeline-in-one-node design (5.3) makes the scan-only match
  the universal fallback and turns each new query class into a new
  operator.
- **New core executor node types** instead of CustomScan: cleaner
  long-term, but touches core executor/planner code and both planners;
  CustomScan gets the same result inside the extension. Revisit if the
  pipeline outgrows CustomScan.
- **Batch slots** (a `TupleTableSlotOps` carrying an Arrow batch between
  stock nodes): would let stock `Agg` consume batches, but per-tuple `Agg`
  dispatch is itself a top cost — replacing the aggregate, not feeding it
  faster, is where the win is. Arrow transport *between regions* arrives
  later as an Arrow-carrying Motion (rule 1 in 5.3), where it crosses a
  process boundary and pays for itself; inside one slice, one region in one
  CustomScan is simpler and faster.
- **A separate Arrow stack for the PAX side** (nanoarrow or a second copy
  of the conversion code): rejected as the default — the tree already
  integrates libarrow as an opt-in dependency (datalake_fdw), and its
  memory pool, decode module and ABI guard are exactly the pieces we would
  otherwise rewrite. Duplicating them buys nothing and splits the
  accounting story. The kit follows the same opt-in pattern
  (`--enable-vec-exec` requires Arrow; without it, PAX builds and runs its
  row path unchanged). nanoarrow remains the documented fallback if
  packaging constraints change.
- **Fixing the row path only** (student-task M1: per-group try blocks,
  cheap column choice): worth doing as a fallback quality bar (PAX
  `count(*)` should never lose to AOCO), but it cannot reach 2x — the
  per-tuple executor model is the ceiling.
