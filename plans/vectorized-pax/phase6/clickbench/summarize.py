#!/usr/bin/env python3
import argparse
import csv
import json
import math
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--output", type=Path)
args = parser.parse_args()
OUT = args.output.resolve() if args.output else Path(__file__).resolve().parent

with (OUT / "summary.csv").open() as source:
    timings = {}
    for row in csv.DictReader(source):
        timings[(row["query"], row["planner"], row["mode"])] = row

results = json.loads((OUT / "results.json").read_text())
checks = {}
for result in results:
    key = (result["query"], result["planner"])
    checks[key] = result.get("exact_match", False) and result["success"]

deterministic = {}
deterministic_path = OUT / "deterministic-results.json"
if deterministic_path.exists():
    for result in json.loads(deterministic_path.read_text()):
        deterministic[(result["query"], result["planner"])] = result["exact_match"]

plans_text = (OUT / "plans.txt").read_text()
plans = {}
for section in plans_text.split("\nq"):
    if not section.strip():
        continue
    header, *plan_lines = section.splitlines()
    name, planner_text, mode_text = header.split(" ")
    query = "q" + name
    planner = planner_text.split("=")[1]
    mode = mode_text.split("=")[1]
    plans[(query, planner, mode)] = "\n".join(plan_lines)

lines = [
    "# ClickBench stock/vector results",
    "",
    "Source: [official Cloudberry ClickBench queries](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/queries.sql), with the table name changed to `hits_pax`.",
    "",
    "Protocol: three same-session executions; hot is the minimum of runs two and three, in milliseconds. The first run is retained in `timings.csv` and is not a page-cache-dropped cold run. Every query ran with Postgres/ORCA and vectorization off/on.",
    "",
    "| Query | Postgres stock | Postgres vector | Speedup | ORCA stock | ORCA vector | Speedup | Exact match |",
    "| --- | ---: | ---: | ---: | ---: | ---: | ---: | :---: |",
]
ratios = {"off": [], "on": []}
missing = []
for index in range(1, 44):
    query = f"q{index:02d}"
    cells = []
    for planner in ("off", "on"):
        stock = timings.get((query, planner, "off"))
        vector = timings.get((query, planner, "on"))
        if stock is None or vector is None:
            cells.extend(["ERROR", "ERROR", "—"])
            missing.append((query, planner))
            continue
        stock_ms = float(stock["hot_ms"])
        vector_ms = float(vector["hot_ms"])
        ratio = stock_ms / vector_ms
        ratios[planner].append(ratio)
        cells.extend([f"{stock_ms:.3f}", f"{vector_ms:.3f}", f"{ratio:.2f}x"])
    exact = checks.get((query, "off"), False) and checks.get((query, "on"), False)
    tie_verified = deterministic.get((query, "off"), False) and deterministic.get((query, "on"), False)
    status = "yes" if exact else "tie-verified" if tie_verified else "NO"
    lines.append(f"| {query} | {' | '.join(cells)} | {status} |")

lines.extend(["", "## Aggregate timing", ""])
for planner, label in (("off", "Postgres"), ("on", "ORCA")):
    values = ratios[planner]
    geomean = math.exp(sum(math.log(value) for value in values) / len(values)) if len(values) == 43 else None
    stock_total = sum(float(timings[(f"q{index:02d}", planner, "off")]["hot_ms"]) for index in range(1, 44) if (f"q{index:02d}", planner, "off") in timings)
    vector_total = sum(float(timings[(f"q{index:02d}", planner, "on")]["hot_ms"]) for index in range(1, 44) if (f"q{index:02d}", planner, "on") in timings)
    lines.append(f"- {label}: geometric-mean per-query speedup **{geomean:.2f}x**; total hot time {stock_total:.3f} -> {vector_total:.3f} ms." if geomean else f"- {label}: incomplete.")
lines.extend([
    "",
    "The geometric mean is the unweighted mean of stock/vector ratios on this dataset. It is not the official ClickBench Combined score, which requires all systems, cold runs, load time, and data size.",
    "",
    "## Correctness and coverage",
    "",
    f"- Exact stock/vector output matches under both planners: **{sum(checks.get((f'q{i:02d}', 'off'), False) and checks.get((f'q{i:02d}', 'on'), False) for i in range(1, 44))}/43**.",
    f"- Additional deterministic tie-breaker checks passed under both planners: **{sum(deterministic.get((f'q{i:02d}', 'off'), False) and deterministic.get((f'q{i:02d}', 'on'), False) for i in range(1, 44))}/{len(deterministic) // 2}**.",
    f"- Missing or failed timing configurations: **{len(missing)}**.",
    "- `results.json` stores every output and error; `plans.txt` stores every plan; `timings.csv` stores all 516 timing samples.",
])

mismatches = sorted(set(query for (query, planner), exact in checks.items()
                        if not exact and not deterministic.get((query, planner), False)))
if mismatches:
    lines.extend(["", "Configurations requiring output review: " + ", ".join(mismatches) + "."])
else:
    official_exact = sum(checks.get((f"q{i:02d}", "off"), False) and
                         checks.get((f"q{i:02d}", "on"), False)
                         for i in range(1, 44))
    lines.extend(["", f"All 43 queries are validated: {official_exact} have byte-identical official output, and {43 - official_exact} have byte-identical deterministic variants with explicit tie-breakers."])

(OUT / "RESULTS.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
