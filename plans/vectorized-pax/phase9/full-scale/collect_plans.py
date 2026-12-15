#!/usr/bin/env python3
import argparse
import csv
from pathlib import Path
import re
import subprocess

OUT = Path(__file__).resolve().parent
ALL_QUERIES = [query.strip() for query in
               (OUT.parent.parent / "phase6/clickbench/queries.sql").read_text().split(";\n")
               if query.strip()]
if len(ALL_QUERIES) != 43:
    raise RuntimeError("expected 43 ClickBench queries")


def psql(sql):
    return subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"], input=sql, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--table", default="hits_pax")
    parser.add_argument("--queries", help="comma-separated names such as q05,q29; default all")
    parser.add_argument("--work-mem-kb", type=int, default=1048576)
    args = parser.parse_args()
    selected = set(args.queries.split(",")) if args.queries else None
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    failures = []

    with (output / "plan-times.csv").open("w", newline="") as times_file, \
         (output / "plans.txt").open("w") as combined:
        writer = csv.writer(times_file)
        writer.writerow(["query", "planner", "mode", "planning_ms", "execution_ms"])
        for index, original in enumerate(ALL_QUERIES, 1):
            name = f"q{index:02d}"
            if selected is not None and name not in selected:
                continue
            query = original.replace("hits_pax", args.table)
            for planner in ("off", "on"):
                for mode in ("off", "on"):
                    prefix = (
                        "SET client_min_messages=WARNING;SET timezone=UTC;"
                        "SET DateStyle='ISO,MDY';"
                        f"SET optimizer={planner};SET vec_exec.mode={mode};"
                        "SET pax.enable_sparse_filter=on;"
                        f"SET work_mem={args.work_mem_kb};"
                    )
                    result = psql(prefix +
                                  "EXPLAIN (ANALYZE, BUFFERS, TIMING OFF, SUMMARY ON) " + query)
                    basename = f"{name}-planner-{planner}-vector-{mode}"
                    (output / f"{basename}.txt").write_text(result.stdout)
                    combined.write(f"\n{name} optimizer={planner} vec_exec.mode={mode}\n")
                    combined.write(result.stdout)
                    planning = re.search(r"Planning Time: ([\d.]+) ms", result.stdout)
                    execution = re.search(r"Execution Time: ([\d.]+) ms", result.stdout)
                    writer.writerow([
                        name, planner, mode,
                        planning.group(1) if planning else "",
                        execution.group(1) if execution else "",
                    ])
                    if result.returncode != 0:
                        failures.append(basename)
                    print(f"{basename} complete", flush=True)
    if failures:
        raise RuntimeError("EXPLAIN ANALYZE failed: " + ", ".join(failures))


if __name__ == "__main__":
    main()
