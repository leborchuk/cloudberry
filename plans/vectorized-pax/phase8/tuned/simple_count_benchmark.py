#!/usr/bin/env python3
import csv
from pathlib import Path
import re
import subprocess

OUT = Path(__file__).resolve().parent
QUERY = next(query.strip() for index, query in enumerate(
    (OUT.parent.parent / "phase6" / "clickbench" / "queries.sql").read_text().split(";\n"), 1)
    if index == 16).replace("hits_pax", "hits_pax_tuned")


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
with (OUT / "simple-count-benchmark-timings.csv").open("w", newline="") as target:
    writer = csv.writer(target)
    writer.writerow(["query", "planner", "mode", "run", "milliseconds"])
    for planner in ("off", "on"):
        for mode in ("off", "on"):
            prefix = (
                "SET client_min_messages=WARNING;SET timezone=UTC;"
                "SET DateStyle='ISO,MDY';"
                f"SET optimizer={planner};SET vec_exec.mode={mode};"
                "SET pax.enable_sparse_filter=on;SET work_mem=1048576;"
            )
            outputs[(planner, mode)] = psql(prefix + QUERY + ";")
            timed = prefix + "\\timing on\n" + ";\n".join([QUERY] * 5) + ";\n"
            timing_output = psql(timed)
            times = [float(value) for value in re.findall(
                r"^Time: ([\d.]+) ms", timing_output, re.M)]
            if len(times) != 5:
                raise RuntimeError(timing_output)
            for run, value in enumerate(times, 1):
                rows.append({"planner": planner, "mode": mode,
                             "run": run, "milliseconds": value})
                writer.writerow(["q16", planner, mode, run, value])
            target.flush()

for planner in ("off", "on"):
    if outputs[(planner, "off")] != outputs[(planner, "on")]:
        raise AssertionError(f"stock/vector output mismatch: {planner}")

lines = [
    "# Simple final count benchmark",
    "",
    "Q16 with Odyssey session pooling, tuned PAX, and `work_mem=1GB`. Five executions per configuration; hot is the minimum of runs two through five. Stock and vector outputs match exactly.",
    "",
    "| Planner | Stock hot (ms) | Vector hot (ms) | Speedup |",
    "| --- | ---: | ---: | ---: |",
]
for planner in ("off", "on"):
    selected = [row for row in rows if row["planner"] == planner]
    stock = min(row["milliseconds"] for row in selected
                if row["mode"] == "off" and row["run"] > 1)
    vector = min(row["milliseconds"] for row in selected
                 if row["mode"] == "on" and row["run"] > 1)
    planner_name = "Postgres" if planner == "off" else "ORCA"
    lines.append(f"| {planner_name} | {stock:.3f} | {vector:.3f} | {stock / vector:.2f}x |")

(OUT / "SIMPLE-COUNT-BENCHMARK.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
