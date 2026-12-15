#!/usr/bin/env python3
import csv
import hashlib
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parent
QUERY_FILE = ROOT.parent.parent / "phase6" / "clickbench" / "queries.sql"
QUERIES = [query.strip() for query in QUERY_FILE.read_text().split(";\n") if query.strip()]
SELECTED = [1, 2, 20, 37, 38, 39, 40, 41, 42, 43]
TABLES = ["hits_pax", "hits_pax_minmax", "hits_pax_bloom", "hits_pax_stats"]


def psql(sql):
    result = subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"],
        input=sql, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if result.returncode:
        raise RuntimeError(result.stdout)
    return result.stdout


rows = []
for number in SELECTED:
    name = f"q{number:02d}"
    original = QUERIES[number - 1]
    for table in TABLES:
        query = original.replace("hits_pax", table)
        for mode in ("off", "on"):
            prefix = (
                "SET client_min_messages=WARNING;SET timezone=UTC;"
                "SET DateStyle='ISO,MDY';SET optimizer=off;"
                f"SET vec_exec.mode={mode};SET pax.enable_sparse_filter=on;"
            )
            output = psql(prefix + query)
            timed = prefix + "\\timing on\n" + ";\n".join([query] * 3) + ";\n"
            timing_output = psql(timed)
            times = [float(value) for value in re.findall(r"^Time: ([\d.]+) ms", timing_output, re.M)]
            if len(times) != 3:
                raise RuntimeError(timing_output)
            for run, milliseconds in enumerate(times, 1):
                rows.append({
                    "query": name, "table": table, "mode": mode,
                    "run": run, "milliseconds": f"{milliseconds:.3f}",
                    "output_sha256": hashlib.sha256(output.encode()).hexdigest(),
                })
    print(f"{name} complete", flush=True)

with (ROOT / "variants.csv").open("w", newline="") as target:
    writer = csv.DictWriter(target, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)
