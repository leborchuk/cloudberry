#!/usr/bin/env python3
import csv
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DIRECTORIES = {
    "base": ROOT.parent / "odyssey" / "pooled",
    "stats_off": ROOT / "stats-off",
    "stats_on": ROOT / "stats-on",
}


def load(path):
    with (path / "summary.csv").open() as source:
        return {
            (row["query"], row["planner"], row["mode"]): float(row["hot_ms"])
            for row in csv.DictReader(source)
        }


timings = {name: load(path) for name, path in DIRECTORIES.items()}
keys = sorted(timings["base"])
assert len(keys) == 172
assert all(keys == sorted(values) for values in timings.values())

rows = []
for key in keys:
    query, planner, mode = key
    base = timings["base"][key]
    off = timings["stats_off"][key]
    on = timings["stats_on"][key]
    rows.append({
        "query": query,
        "planner": planner,
        "mode": mode,
        "base_hot_ms": f"{base:.3f}",
        "stats_off_hot_ms": f"{off:.3f}",
        "stats_on_hot_ms": f"{on:.3f}",
        "stats_on_vs_off": f"{off / on:.6f}",
        "stats_on_vs_base": f"{base / on:.6f}",
    })

with (ROOT / "comparison.csv").open("w", newline="") as target:
    writer = csv.DictWriter(target, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)

for name, path in DIRECTORIES.items():
    results = json.loads((path / "results.json").read_text())
    assert len(results) == 172 and all(result["success"] for result in results)
    with (path / "timings.csv").open() as source:
        assert sum(1 for _ in csv.DictReader(source)) == 516

lines = [
    "# PAX min/max and Bloom filter experiment",
    "",
    "All three configurations ran through the same Odyssey session pool. `base` is `hits_pax` without min/max or Bloom options. `stats_off` and `stats_on` use the separate `hits_pax_stats` copy with identical rows, distribution, and compression, with `pax.enable_sparse_filter` disabled and enabled respectively. The copy has min/max on 16 predicate columns and Bloom filters on `UserID`, `RefererHash`, and `URLHash`.",
    "",
    "Times are the minimum of runs two and three, in milliseconds. Speedup is baseline divided by measured time, so values above 1.0 are improvements.",
    "",
    "| Planner | Vector | Base total | Stats off total | Stats on total | On/off speedup | On/base speedup |",
    "| --- | --- | ---: | ---: | ---: | ---: | ---: |",
]
for planner in ("off", "on"):
    for mode in ("off", "on"):
        selected = [row for row in rows if row["planner"] == planner and row["mode"] == mode]
        totals = {column: sum(float(row[column]) for row in selected)
                  for column in ("base_hot_ms", "stats_off_hot_ms", "stats_on_hot_ms")}
        lines.append(
            f"| {'Postgres' if planner == 'off' else 'ORCA'} | {mode} | "
            f"{totals['base_hot_ms']:.3f} | {totals['stats_off_hot_ms']:.3f} | {totals['stats_on_hot_ms']:.3f} | "
            f"{totals['stats_off_hot_ms'] / totals['stats_on_hot_ms']:.3f}x | "
            f"{totals['base_hot_ms'] / totals['stats_on_hot_ms']:.3f}x |"
        )

candidates = {"q01", "q02", "q11", "q12", "q13", "q14", "q15", "q20", "q37", "q38", "q39", "q40", "q41", "q42", "q43"}
lines.extend([
    "",
    "## Predicate candidates (Postgres planner)",
    "",
    "| Query | Vector | Base | Stats off | Stats on | On/off speedup |",
    "| --- | --- | ---: | ---: | ---: | ---: |",
])
for row in rows:
    if row["query"] in candidates and row["planner"] == "off":
        lines.append(
            f"| {row['query']} | {row['mode']} | {float(row['base_hot_ms']):.3f} | "
            f"{float(row['stats_off_hot_ms']):.3f} | {float(row['stats_on_hot_ms']):.3f} | "
            f"{float(row['stats_on_vs_off']):.2f}x |"
        )

variant_groups = {}
with (ROOT / "variants.csv").open() as source:
    for row in csv.DictReader(source):
        key = (row["query"], row["table"], row["mode"])
        variant_groups.setdefault(key, []).append(float(row["milliseconds"]))
assert len(variant_groups) == 80 and all(len(values) == 3 for values in variant_groups.values())

lines.extend([
    "",
    "## Min/max and Bloom isolation",
    "",
    "These are separate three-run Postgres-planner measurements through Odyssey. Each cell shows hot milliseconds and speedup against the original table with the same vector setting.",
    "",
    "| Query | Vector | Min/max only | Bloom only | Combined |",
    "| --- | --- | ---: | ---: | ---: |",
])
for number in (2, 20, 37, 38, 39, 40, 41, 42, 43):
    query = f"q{number:02d}"
    for mode in ("off", "on"):
        base = min(variant_groups[(query, "hits_pax", mode)][1:])
        cells = []
        for table in ("hits_pax_minmax", "hits_pax_bloom", "hits_pax_stats"):
            value = min(variant_groups[(query, table, mode)][1:])
            cells.append(f"{value:.3f} ({base / value:.2f}x)")
        lines.append(f"| {query} | {mode} | {' | '.join(cells)} |")

lines.extend([
    "",
    "## Conclusions",
    "",
    "Min/max statistics are responsible for the consistent q37–q43 improvements. They also provide the q20 gain. Bloom-only copies did not improve q20 or q41 and were often slower; q42 improved less than with min/max alone. Do not add Bloom filters to the benchmark table based on this evidence.",
    "",
    "Use a focused min/max list for `AdvEngineID`, `UserID`, `EventDate`, `CounterID`, `IsRefresh`, `DontCountHits`, `IsLink`, `IsDownload`, `TraficSourceID`, `RefererHash`, and `URLHash`. The experiment included five text columns, but q11–q15 had no consistent vector-mode gain and substring `LIKE` cannot use these statistics. Clustering by `CounterID, EventDate` could strengthen pruning, but requires a separate measurement because it changes physical row order.",
    "",
    "Detailed `EXPLAIN ANALYZE` output confirms the mechanism. With sparse filtering enabled, q41 and q42 each rejected two of four files on every segment and reduced rows reaching the stock filter from about 317k to 149k on the logged segment. Q20 rejected one of four files on the logged segment. See `profile.log`.",
    "",
    "Storage is 94,249,657 bytes for the original table, 94,257,639 for min/max only, 94,545,241 for Bloom only, and 94,553,079 for both. Min/max adds 7,982 bytes and the combined copy adds 303,422 bytes (0.32%). The combined copy loaded in 1.665 seconds; a matched original-table load was not measured, so this is not an isolated write-overhead number.",
    "",
    "Full-suite hot totals improved 2.7% for stock Postgres and 1.1% for vector Postgres against the original table, but ORCA vector totals regressed 4.9%. Unfiltered queries showed substantial timing variation, so only predicate-level wins supported by pruning evidence should be attributed to the statistics. Keep the current narrow vector-plan eligibility unchanged.",
    "",
    "All 43 queries succeeded in each full-suite configuration, with 516 samples per configuration. The stats-on stock/vector correctness checks and all 14 deterministic tie-breaker checks passed. The variant harness has 240 samples; official-output hashes differ only for q39–q41, whose ordering is tie-sensitive and which are covered by the deterministic full-suite checks.",
    "",
    "Min/max supports range and equality pruning; Bloom filters support equality and `IN`. Statistics are built during writes. Raw outputs, plans, and timing samples are in `stats-on/` and `stats-off/`; the matched original-table Odyssey run is in `../odyssey/pooled/`.",
])
(ROOT / "RESULTS.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
