# Phase 0 `count(*)`: results and flamegraph analysis

## Executive summary

The local Phase 0 `count(*)` investigation is complete for TPC-H SF10 `lineitem` and a one-million-row ClickBench `hits` subset.

The main result is mixed:

- The expected general PAX `count(*)` gap is **not reproduced on SF10**. PAX and AOCO both take approximately 1.0 second end to end, while AO row takes approximately 4.0 seconds.
- The PAX per-row execution hypothesis is **supported by the CPU profiles**. On SF10, PAX spends 44.09% of sampled P-core cycles in storage row glue, compared with 30.77% for AOCO. The deep `OrcGroup/OrcReader/TableReader/PaxScanDesc` chain is prominent in the PAX flamegraph.
- Decompression does **not** explain the PAX difference in these runs. It accounts for 4.83% of PAX and 5.73% of AOCO P-core cycles. AOCO spends considerably more in column decode/read than PAX.
- The stock executor and aggregate account for approximately half of both profiles: 50.24% for PAX and 51.45% for AOCO. Row-at-a-time execution is therefore a substantial cost in both formats.
- The hypothesized 30–50 ms fixed query cost is **not reproduced locally**. A fresh-session empty-PAX count has a 1.47 ms median with the Postgres planner and 4.75 ms with ORCA.
- ORCA plans PAX natively and produces the same two-stage aggregate shape as the Postgres planner for nonempty tables.

The measurements support the architectural concern about per-row processing. They do not demonstrate a vectorized-engine speedup, and they do not re-measure the published full ClickBench gap.

## What was measured

Cloudberry revision `f3056cb9666fc8d938b4f5c9c113499289f16adf`, optimized with `-O2 -g -fno-omit-frame-pointer`, assertions disabled, and PAX built in Release mode.

The cluster has one coordinator and three primary segments on port 15340, with no mirrors or standby. All segment storage is local. `enable_parallel=off`.

Datasets:

| Dataset | Rows per table | Formats |
| --- | ---: | --- |
| TPC-H SF10 `lineitem` | 59,986,052 | heap, AO row, AOCO, PAX |
| ClickBench `hits` subset | 1,000,000 | heap, AO row, AOCO, PAX |

AO row, AOCO, and PAX use Zstandard level 1. Every count returned the expected exact row count. SF10 was generated with Mingli Zhang's `pg_tpch`; the ClickBench subset contains the first million rows of the official dataset.

The timing harness executed each query seven times in one session and summarized runs 2–7. Both planners were measured. Each perf capture then used a separate warmed session and ran 20 counts under `perf stat` plus another 20 under `perf record` on the content-0 reader.

## How much time the queries take

### End-to-end timings

Values below are medians over six post-warmup executions, with min–max in parentheses. They include planning, dispatch, execution, motion, and the client round trip measured by psql `\timing`.

| Dataset | Format | Postgres planner | ORCA |
| --- | --- | ---: | ---: |
| ClickBench 1M | heap | 63.17 ms (60.72–67.41) | 64.16 ms (63.38–64.46) |
| ClickBench 1M | AO row | 200.14 ms (187.41–207.17) | 192.47 ms (179.77–211.26) |
| ClickBench 1M | AOCO | 26.93 ms (18.07–32.44) | 28.06 ms (19.99–29.92) |
| ClickBench 1M | PAX | 29.46 ms (20.79–30.61) | 33.59 ms (22.57–36.92) |
| TPC-H SF10 | heap | 1015.35 ms (995.15–1268.88) | 1458.47 ms (1205.59–1795.80) |
| TPC-H SF10 | AO row | 3949.74 ms (3355.36–3988.01) | 4019.87 ms (3945.11–4050.02) |
| TPC-H SF10 | AOCO | 998.09 ms (993.14–1021.80) | 1001.92 ms (979.83–1003.25) |
| TPC-H SF10 | PAX | 991.02 ms (973.72–1010.36) | 1004.12 ms (971.64–1018.10) |

For SF10, the PAX/AOCO median ratio is 0.993 with the Postgres planner and 1.002 with ORCA. This is a tie within the observed variance. For ClickBench, PAX is 9.4% slower by Postgres-planner median and 19.7% slower by ORCA median, although the small-query samples are noisy.

### Timings during profiling

Profiling does not change the overall conclusion:

| Capture | `perf stat` query median | `perf record` query median | Content-0 `perf stat` task clock, 20 queries |
| --- | ---: | ---: | ---: |
| SF10 PAX | 1004.85 ms | 1009.32 ms | 15.578 s |
| SF10 AOCO | 999.63 ms | 1000.18 ms | 13.695 s |
| ClickBench PAX | 29.44 ms | 29.98 ms | 285.20 ms |
| ClickBench AOCO | 26.89 ms | 26.80 ms | 224.48 ms |

End-to-end SF10 latency remains nearly equal. The profiled PAX content-0 reader nevertheless uses 13.8% more task clock than AOCO over the 20 `perf stat` queries. This shows why one backend's CPU profile and whole-query wall time must be interpreted together.

### Fixed per-query cost

| Query | Session | Postgres planner | ORCA |
| --- | --- | ---: | ---: |
| `SELECT 1` | reused | 0.043 ms | 0.471 ms |
| `SELECT 1` | fresh | 0.140 ms | 4.529 ms |
| empty PAX `count(*)` | reused | 0.201 ms | 0.936 ms |
| empty PAX `count(*)` | fresh | 1.474 ms | 4.752 ms |

The fresh-session empty-PAX cost includes planning, dispatch, reader-gang creation, interconnect setup, and cold session caches. It is far below 30–50 ms on this three-segment cluster. This is a local result; the published 14-segment machine-class setup requires its own measurement.

## Flamegraph comparison

Primary SF10 graphs:

- [PAX flamegraph](lineitem_sf10_pax-planner-off.svg) — [raw perf data](lineitem_sf10_pax-planner-off.perf.data)
- [AOCO flamegraph](lineitem_sf10_aoco-planner-off.svg) — [raw perf data](lineitem_sf10_aoco-planner-off.perf.data)

ClickBench subset graphs:

- [PAX flamegraph](hits_pax-planner-off.svg) — [raw perf data](hits_pax-planner-off.perf.data)
- [AOCO flamegraph](hits_aoco-planner-off.svg) — [raw perf data](hits_aoco-planner-off.perf.data)

The capture used user-space cycles at 199 Hz with 8 KiB DWARF call graphs. No samples were lost. The Intel hybrid CPU splits cycles into `cpu_core` and `cpu_atom` events. `stackcollapse-perf.pl` selects the first event, so the SVGs and category percentages below describe P-core cycles. The raw files retain both events.

The SF10 graphs contain 3,146 PAX and 2,838 AOCO P-core samples. The ClickBench graphs contain only 66 PAX and 48 AOCO P-core samples, so their percentages are directional rather than precise.

### Where PAX and AOCO spend CPU

Each complete stack was assigned once, using mutually exclusive rules in [analyze_profiles.py](analyze_profiles.py). `executor_agg` includes the stock scan executor, expression evaluation, aggregate transition dispatch, and `int8inc`. `storage_row_glue` includes per-row storage access, slot management reached through storage, tuple IDs, and visibility checks. Full values are in [profile-summary.csv](profile-summary.csv).

| SF10 P-core category | PAX | AOCO |
| --- | ---: | ---: |
| Decompression | 4.83% | 5.73% |
| Column decode/read | 0.10% | 12.05% |
| Metadata/open | 0.74% | 0.00% |
| Storage row glue | **44.09%** | **30.77%** |
| Stock executor and aggregate | **50.24%** | **51.45%** |

PAX's row-glue stack receives 31.85 billion sampled cycles versus 20.10 billion for AOCO, 58.5% more in these captures. AOCO's decode/read stack receives 7.87 billion cycles versus 0.07 billion for PAX, which offsets part of that difference. Decompression is similar in absolute share and is not the main PAX/AOCO distinction.

The graphs make the structural difference visible:

- PAX has a broad, deep C++ chain through `CCPaxAccessMethod::ScanGetNextSlot`, `PaxScanDesc::GetNextSlot`, `TableReader::ReadTuple`, `OrcReader::ReadTuple`, and `OrcGroup::ReadTuple`.
- AOCO has a shallower storage path centered on `aoco_getnextslot`, `aocs_getnext_noqual`, datum-stream advancement, tuple-ID handling, and visibility checks.
- Both converge into `SeqNext`, `ExecScan`, `fetch_input_tuple`, `ExecAgg`, and expression interpretation. This common portion is approximately half of each profile.

### Largest self-time leaf functions on SF10

These are leaf/self-time percentages from the folded P-core stacks, rather than inclusive parent-frame widths.

| PAX leaf | PAX | AOCO leaf | AOCO |
| --- | ---: | --- | ---: |
| `pax::OrcGroup::ReadTuple` | 15.31% | `ExecInterpExpr` | 13.68% |
| `ExecInterpExpr` | 13.34% | `aocs_getnext_noqual` | 12.58% |
| `pax::OrcReader::ReadTuple` | 5.57% | `DatumStreamBlockRead_AdvanceDense` | 8.64% |
| `tts_virtual_clear` | 5.14% | `tts_virtual_clear` | 7.09% |
| `ExecScan` | 5.01% | `[libzstd.so.1.5.5]` | 5.73% |
| `[libzstd.so.1.5.5]` | 4.64% | `aoco_getnextslot` | 4.18% |
| `pax::TableReader::ReadTuple` | 4.41% | `ExecScan` | 3.82% |
| `CCPaxAccessMethod::ScanGetNextSlot` | 3.96% | `ExecProcNodeGPDB` | 3.26% |
| `PaxCommColumn<int>::GetDatum` | 3.82% | `ExecScanFetch` | 3.05% |
| `MemoryContextSwitchTo` | 2.53% | `int8inc` | 2.06% |
| `int8inc` | 1.15% | | |

The PAX-specific chain is a measured hotspot, not just a code-reading inference. At the same time, `ExecInterpExpr`, slot clearing, executor dispatch, and aggregate work are large in both formats.

### ClickBench profile cross-check

| ClickBench P-core category | PAX | AOCO |
| --- | ---: | ---: |
| Decompression | 0.00% sampled | 0.00% sampled |
| Column decode/read | 0.00% | 5.16% |
| Metadata/open | 5.63% | 0.00% |
| Storage row glue | 48.53% | 48.66% |
| Stock executor and aggregate | 45.84% | 46.18% |

The ClickBench graphs again show PAX's deep row-reading chain, including `OrcGroup::ReadTuple` at 18.48% self time and `PaxCommColumn<short>::GetDatum` at 8.57%. PAX metadata/open is visible at 5.63%, consistent with small queries repeatedly opening four micro-partitions per segment. These graphs have few samples and should not be used for fine-grained ranking.

### Hardware-counter limitations

The host's hybrid CPU reports separate `cpu_core` and `cpu_atom` events with different enablement times. Perf scales their displayed counts when an event is active for only part of the interval. For example, the SF10 PAX E-core cycles cover about 0.184 seconds at 1% enablement, while its task clock covers the full 15.578 seconds. Summing those values would produce invalid combined cycles, IPC, and cache-miss ratios.

The analysis therefore keeps core and atom counters separate and marks them as scaled in [capture-summary.csv](capture-summary.csv). No combined counter ratio is used for the conclusions. Task-clock and the P-core flamegraphs still provide the timing and attribution evidence used above. The raw CSVs remain available for a future fixed-affinity, unscaled capture.

## Hypothesis verdicts

| Hypothesis | Verdict | Evidence |
| --- | --- | --- |
| PAX loses to AOCO and AO row on `count(*)` today | **Rejected as a general statement** | SF10 PAX ties AOCO and is about 4x faster than AO row. PAX is slower than AOCO on the smaller ClickBench case but remains much faster than AO row. |
| PAX's per-row C++ scan chain is a substantial cost | **Supported** | 44.09% of SF10 PAX P-core cycles are storage row glue; the individual `ReadTuple`/`GetDatum` functions are leading self-time hotspots. |
| PAX decompression is the primary cause of the difference | **Rejected for these runs** | PAX decompression share is 4.83%, slightly below AOCO's 5.73%. AOCO has the larger decode/read share. |
| Stock executor/aggregate work is significant even after storage costs | **Supported** | It is 50.24% of PAX and 51.45% of AOCO SF10 P-core cycles. |
| ORCA cannot plan PAX natively or needs a materially different count plan | **Rejected** | ORCA emits native PAX `Seq Scan` with the same two-stage aggregate shape and no fallback notice. |
| A fresh query necessarily pays a 30–50 ms local dispatch/gang floor | **Rejected for this cluster** | Fresh empty-PAX medians are 1.47 ms and 4.75 ms. |
| Vectorization will deliver a particular end-to-end or ClickBench speedup | **Untested** | These are stock-engine baseline measurements. No vectorized implementation was benchmarked, and the full ClickBench workload was not run. |

## Current situation

The local Phase 0 `count(*)` baseline now has reproducible timings, exact-result checks, plans, storage metadata, raw perf data, counters, decoded samples, folded stacks, and flamegraphs. The initial optimized-build and perf-access problems are resolved.

The main open assumption has been narrowed: the profile shows substantial per-row work in PAX and in the common executor, while the expected SF10 PAX storage-format penalty is absent. PAX's extra C++ row glue is visible, but AOCO's decode/read work compensates enough to produce nearly equal SF10 wall time.

This completes the local `count(*)` evidence needed for the next design decision. SF100, cold runs, parallelism, the full 43-query ClickBench suite, and the published-machine-class baseline remain separate Phase 0/workstream-B measurements.
