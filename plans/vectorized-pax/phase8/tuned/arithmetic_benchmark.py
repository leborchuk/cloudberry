#!/usr/bin/env python3
import csv
from pathlib import Path
import re
import subprocess

OUT = Path(__file__).resolve().parent
QUERY = next(query.strip() for index, query in enumerate(
    (OUT.parent.parent / "phase6" / "clickbench" / "queries.sql").read_text().split(";\n"), 1)
    if index == 30).replace("hits_pax", "hits_pax_tuned")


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
with (OUT / "arithmetic-benchmark-timings.csv").open("w", newline="") as target:
    writer = csv.writer(target)
    writer.writerow(["query", "mode", "run", "milliseconds"])
    for mode in ("off", "on"):
        prefix = (
            "SET client_min_messages=WARNING;SET timezone=UTC;"
            "SET DateStyle='ISO,MDY';SET optimizer=off;"
            f"SET vec_exec.mode={mode};SET pax.enable_sparse_filter=on;"
            "SET work_mem=1048576;"
        )
        outputs[mode] = psql(prefix + QUERY + ";")
        timed = prefix + "\\timing on\n" + ";\n".join([QUERY] * 5) + ";\n"
        timing_output = psql(timed)
        times = [float(value) for value in re.findall(
            r"^Time: ([\d.]+) ms", timing_output, re.M)]
        if len(times) != 5:
            raise RuntimeError(timing_output)
        for run, value in enumerate(times, 1):
            rows.append({"mode": mode, "run": run, "milliseconds": value})
            writer.writerow(["q30", mode, run, value])
        target.flush()

if outputs["off"] != outputs["on"]:
    raise AssertionError("stock/vector q30 output mismatch")
stock = min(row["milliseconds"] for row in rows if row["mode"] == "off" and row["run"] > 1)
vector = min(row["milliseconds"] for row in rows if row["mode"] == "on" and row["run"] > 1)
lines = [
    "# Vector arithmetic benchmark",
    "",
    "Q30 with Postgres planner, Odyssey session pooling, and `work_mem=1GB`. Five executions; hot is the minimum of runs two through five. Stock and vector outputs match exactly.",
    "",
    "| Stock hot (ms) | Vector hot (ms) | Speedup |",
    "| ---: | ---: | ---: |",
    f"| {stock:.3f} | {vector:.3f} | {stock / vector:.2f}x |",
]
(OUT / "ARITHMETIC-BENCHMARK.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
