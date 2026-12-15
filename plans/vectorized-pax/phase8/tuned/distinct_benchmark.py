#!/usr/bin/env python3
import csv
import json
from pathlib import Path
import re
import subprocess

OUT = Path(__file__).resolve().parent
QUERIES = {
    "q05_int8": "SELECT COUNT(DISTINCT UserID) FROM hits_pax_tuned",
    "q06_text": "SELECT COUNT(DISTINCT SearchPhrase) FROM hits_pax_tuned",
}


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
with (OUT / "distinct-benchmark-timings.csv").open("w", newline="") as target:
    writer = csv.writer(target)
    writer.writerow(["query", "work_mem", "mode", "run", "milliseconds"])
    for name, query in QUERIES.items():
        for work_mem in ("default", "64"):
            for mode in ("off", "on"):
                prefix = (
                    "SET client_min_messages=WARNING;SET timezone=UTC;"
                    "SET DateStyle='ISO,MDY';SET optimizer=off;"
                    f"SET vec_exec.mode={mode};SET pax.enable_sparse_filter=on;"
                )
                if work_mem == "64":
                    prefix += "SET work_mem=64;"
                output = psql(prefix + query + ";")
                outputs[(name, work_mem, mode)] = output
                timed = prefix + "\\timing on\n" + ";\n".join([query] * 5) + ";\n"
                timing_output = psql(timed)
                times = [float(value) for value in re.findall(
                    r"^Time: ([\d.]+) ms", timing_output, re.M)]
                if len(times) != 5:
                    raise RuntimeError(timing_output)
                for run, value in enumerate(times, 1):
                    rows.append({"query": name, "work_mem": work_mem,
                                 "mode": mode, "run": run, "milliseconds": value})
                    writer.writerow([name, work_mem, mode, run, value])
                target.flush()

for name in QUERIES:
    for work_mem in ("default", "64"):
        if outputs[(name, work_mem, "off")] != outputs[(name, work_mem, "on")]:
            raise AssertionError(f"stock/vector mismatch: {name}, work_mem={work_mem}")

lines = [
    "# Exact distinct benchmark",
    "",
    "Postgres planner, Odyssey session pooling, and the tuned PAX table. Each configuration has five executions; hot is the minimum of runs two through five. All stock/vector outputs match exactly.",
    "",
    "| Query | work_mem | Stock hot (ms) | Vector hot (ms) | Speedup |",
    "| --- | ---: | ---: | ---: | ---: |",
]
for name in QUERIES:
    for work_mem in ("default", "64"):
        selected = [row for row in rows if row["query"] == name and row["work_mem"] == work_mem]
        stock = min(row["milliseconds"] for row in selected if row["mode"] == "off" and row["run"] > 1)
        vector = min(row["milliseconds"] for row in selected if row["mode"] == "on" and row["run"] > 1)
        lines.append(f"| {name} | {work_mem} | {stock:.3f} | {vector:.3f} | {stock / vector:.2f}x |")

(OUT / "DISTINCT-BENCHMARK.md").write_text("\n".join(lines) + "\n")
(OUT / "distinct-benchmark-outputs.json").write_text(json.dumps([
    {"query": name, "work_mem": work_mem, "mode": mode, "output": output}
    for (name, work_mem, mode), output in outputs.items()
], indent=2))
print("\n".join(lines))
