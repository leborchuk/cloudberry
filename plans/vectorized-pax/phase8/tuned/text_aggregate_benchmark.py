#!/usr/bin/env python3
import csv
from pathlib import Path
import re
import subprocess

OUT = Path(__file__).resolve().parent
QUERIES = [query.strip() for query in
           (OUT.parent.parent / "phase6" / "clickbench" / "queries.sql").read_text().split(";\n")
           if query.strip()]
BENCHMARKS = [(f"q{index:02d}_{planner_name}", index, planner)
              for index in (21, 22, 23)
              for planner, planner_name in (("off", "postgres"), ("on", "orca"))]


def psql(sql):
    result = subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"],
        input=sql, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if result.returncode:
        raise RuntimeError(result.stdout)
    return result.stdout


rows = []
outputs = {}
with (OUT / "text-aggregate-benchmark-timings.csv").open("w", newline="") as target:
    writer = csv.writer(target)
    writer.writerow(["query", "planner", "mode", "run", "milliseconds"])
    for name, index, planner in BENCHMARKS:
        query = QUERIES[index - 1].replace("hits_pax", "hits_pax_tuned")
        for mode in ("off", "on"):
            prefix = (
                "SET client_min_messages=WARNING;SET timezone=UTC;"
                "SET DateStyle='ISO,MDY';"
                f"SET optimizer={planner};SET vec_exec.mode={mode};"
                "SET pax.enable_sparse_filter=on;SET work_mem=1048576;"
            )
            outputs[(name, mode)] = psql(prefix + query + ";")
            timed = prefix + "\\timing on\n" + ";\n".join([query] * 5) + ";\n"
            timing_output = psql(timed)
            times = [float(value) for value in re.findall(
                r"^Time: ([\d.]+) ms", timing_output, re.M)]
            if len(times) != 5:
                raise RuntimeError(timing_output)
            for run, value in enumerate(times, 1):
                rows.append({"query": name, "planner": planner, "mode": mode,
                             "run": run, "milliseconds": value})
                writer.writerow([name, planner, mode, run, value])
            target.flush()

for name, _, _ in BENCHMARKS:
    if outputs[(name, "off")] != outputs[(name, "on")]:
        raise AssertionError(f"stock/vector output mismatch: {name}")

lines = [
    "# Text aggregate and selective scan benchmark",
    "",
    "Odyssey session pooling, tuned PAX, and `work_mem=1GB`. Five executions per configuration; hot is the minimum of runs two through five. All stock/vector outputs match exactly.",
    "",
    "| Query | Planner | Stock hot (ms) | Vector hot (ms) | Speedup |",
    "| --- | --- | ---: | ---: | ---: |",
]
for name, _, planner in BENCHMARKS:
    selected = [row for row in rows if row["query"] == name]
    stock = min(row["milliseconds"] for row in selected
                if row["mode"] == "off" and row["run"] > 1)
    vector = min(row["milliseconds"] for row in selected
                 if row["mode"] == "on" and row["run"] > 1)
    planner_name = "Postgres" if planner == "off" else "ORCA"
    lines.append(f"| {name} | {planner_name} | {stock:.3f} | {vector:.3f} | {stock / vector:.2f}x |")

(OUT / "TEXT-AGGREGATE-BENCHMARK.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
