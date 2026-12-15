#!/usr/bin/env python3
import argparse
import csv
import json
from pathlib import Path
import re
import subprocess

OUT = Path(__file__).resolve().parent
RUNS = 3
QUERIES = [query.strip() for query in (OUT / "queries.sql").read_text().split(";\n") if query.strip()]
if len(QUERIES) != 43:
    raise RuntimeError(f"expected 43 ClickBench queries, found {len(QUERIES)}")


def psql(sql):
    result = subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"], input=sql, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    return result.returncode, result.stdout


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, default=OUT)
    parser.add_argument("--table", default="hits_pax")
    parser.add_argument("--sparse-filter", choices=("on", "off"), default="on")
    parser.add_argument("--work-mem-kb", type=int)
    args = parser.parse_args()
    if args.work_mem_kb is not None and args.work_mem_kb < 64:
        parser.error("--work-mem-kb must be at least 64")
    queries = [query.replace("hits_pax", args.table) for query in QUERIES]
    output_dir = args.output.resolve()
    output_dir.mkdir(parents=True, exist_ok=True)

    results = []
    with (output_dir / "timings.csv").open("w", newline="") as timing_file, \
         (output_dir / "plans.txt").open("w") as plans:
        writer = csv.writer(timing_file)
        writer.writerow(["query", "planner", "mode", "run", "milliseconds"])
        for index, query in enumerate(queries, 1):
            name = f"q{index:02d}"
            for planner in ("off", "on"):
                outputs = {}
                successes = {}
                for mode in ("off", "on"):
                    prefix = (
                        "SET client_min_messages=WARNING;SET timezone=UTC;"
                        "SET DateStyle='ISO,MDY';"
                        f"SET optimizer={planner};SET vec_exec.mode={mode};"
                        f"SET pax.enable_sparse_filter={args.sparse_filter};"
                        + (f"SET work_mem={args.work_mem_kb};"
                           if args.work_mem_kb is not None else "")
                    )
                    plans.write(f"\n{name} optimizer={planner} vec_exec.mode={mode}\n")
                    rc, plan = psql(prefix + "EXPLAIN (COSTS OFF) " + query)
                    plans.write(plan)
                    rc, output = psql(prefix + query)
                    outputs[mode] = output
                    successes[mode] = rc == 0
                    results.append({
                        "query": name, "planner": planner, "mode": mode,
                        "success": rc == 0, "output": output,
                    })
                    if rc != 0:
                        continue
                    timed = prefix + "\\timing on\n" + ";\n".join([query] * RUNS) + ";\n"
                    rc, timing_output = psql(timed)
                    times = [float(value) for value in re.findall(
                        r"^Time: ([\d.]+) ms", timing_output, re.M)]
                    if rc != 0 or len(times) != RUNS:
                        results[-1]["timing_error"] = timing_output
                        continue
                    for run, value in enumerate(times, 1):
                        writer.writerow([name, planner, mode, run, value])
                    timing_file.flush()
                results[-2]["exact_match"] = (
                    successes["off"] and successes["on"] and outputs["off"] == outputs["on"]
                )
                results[-1]["exact_match"] = results[-2]["exact_match"]
            print(f"{name} complete", flush=True)

    (output_dir / "results.json").write_text(json.dumps(results, indent=2))
    groups = {}
    with (output_dir / "timings.csv").open() as source:
        for row in csv.DictReader(source):
            key = (row["query"], row["planner"], row["mode"])
            groups.setdefault(key, []).append(float(row["milliseconds"]))
    with (output_dir / "summary.csv").open("w", newline="") as target:
        writer = csv.writer(target)
        writer.writerow(["query", "planner", "mode", "first_ms", "hot_ms"])
        for key, values in groups.items():
            writer.writerow([*key, f"{values[0]:.3f}", f"{min(values[1:]):.3f}"])


if __name__ == "__main__":
    main()
