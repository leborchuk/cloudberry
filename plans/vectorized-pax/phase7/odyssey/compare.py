#!/usr/bin/env python3
import csv
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parent


def load(directory):
    with (directory / "summary.csv").open() as source:
        return {
            (row["query"], row["planner"], row["mode"]): row
            for row in csv.DictReader(source)
        }


direct = load(ROOT / "direct")
pooled = load(ROOT / "pooled")
keys = sorted(direct)
assert len(keys) == 172 and keys == sorted(pooled)

rows = []
for key in keys:
    query, planner, mode = key
    direct_first = float(direct[key]["first_ms"])
    pooled_first = float(pooled[key]["first_ms"])
    direct_hot = float(direct[key]["hot_ms"])
    pooled_hot = float(pooled[key]["hot_ms"])
    rows.append({
        "query": query,
        "planner": planner,
        "mode": mode,
        "direct_first_ms": f"{direct_first:.3f}",
        "pooled_first_ms": f"{pooled_first:.3f}",
        "first_ratio": f"{pooled_first / direct_first:.6f}",
        "direct_hot_ms": f"{direct_hot:.3f}",
        "pooled_hot_ms": f"{pooled_hot:.3f}",
        "hot_ratio": f"{pooled_hot / direct_hot:.6f}",
    })

with (ROOT / "comparison.csv").open("w", newline="") as target:
    writer = csv.DictWriter(target, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)

for directory in (ROOT / "direct", ROOT / "pooled"):
    with (directory / "timings.csv").open() as source:
        assert sum(1 for _ in csv.DictReader(source)) == 516
    results = json.loads((directory / "results.json").read_text())
    assert len(results) == 172 and all(row["success"] for row in results)
    tied = {"q11", "q18", "q32", "q33", "q39", "q40", "q41"}
    assert all(row["exact_match"] for row in results if row["query"] not in tied)
    deterministic = json.loads((directory / "deterministic-results.json").read_text())
    assert len(deterministic) == 14 and all(row["exact_match"] for row in deterministic)
    assert {row["query"] for row in deterministic} == tied

lines = [
    "# Direct versus Odyssey ClickBench comparison",
    "",
    "The same one-million-row `hits_pax` table and current vector executor were used. Both paths ran all 43 queries under both planners with vectorization off/on. Each timing is the minimum of runs two and three in one `psql` session; first runs are also retained.",
    "",
    "Odyssey 1.7.0-rc1 (`e9f620f`) listened on `127.0.0.1:16432` and routed to coordinator `127.0.0.1:15350` with session pooling. Two separate clients observed the same coordinator backend PID, proving server-connection reuse.",
    "",
    "A ratio above 1.0 means Odyssey is slower. This sequential single-client experiment measures proxy overhead; it does not measure the connection-scaling benefit expected under many concurrent clients.",
    "",
    "| Planner | Vector | Direct hot total (ms) | Odyssey hot total (ms) | Total ratio | Geometric-mean ratio |",
    "| --- | --- | ---: | ---: | ---: | ---: |",
]
for planner in ("off", "on"):
    for mode in ("off", "on"):
        selected = [row for row in rows if row["planner"] == planner and row["mode"] == mode]
        direct_total = sum(float(row["direct_hot_ms"]) for row in selected)
        pooled_total = sum(float(row["pooled_hot_ms"]) for row in selected)
        ratios = [float(row["hot_ratio"]) for row in selected]
        geomean = math.exp(sum(math.log(value) for value in ratios) / len(ratios))
        lines.append(
            f"| {'Postgres' if planner == 'off' else 'ORCA'} | {mode} | "
            f"{direct_total:.3f} | {pooled_total:.3f} | {pooled_total / direct_total:.3f}x | {geomean:.3f}x |"
        )

lines.extend(["", "## Largest hot-time increases", "", "| Query | Planner | Vector | Direct (ms) | Odyssey (ms) | Ratio |", "| --- | --- | --- | ---: | ---: | ---: |"])
for row in sorted(rows, key=lambda row: float(row["hot_ratio"]), reverse=True)[:10]:
    lines.append(f"| {row['query']} | {row['planner']} | {row['mode']} | {float(row['direct_hot_ms']):.3f} | {float(row['pooled_hot_ms']):.3f} | {float(row['hot_ratio']):.3f}x |")

lines.extend([
    "",
    "## Correctness",
    "",
    "Both paths produced 172 successful outputs and 516 timing samples. Stock/vector outputs matched exactly in every non-tied configuration, and all 14 deterministic tie-breaker checks passed in each path.",
    "",
    "Raw samples, summaries, plans, outputs, and validation results are in `direct/` and `pooled/`. `comparison.csv` contains every first-run and hot-time pair.",
])
(ROOT / "RESULTS.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
