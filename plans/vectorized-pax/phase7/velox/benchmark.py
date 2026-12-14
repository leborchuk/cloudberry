#!/usr/bin/env python3
import csv
import json
import math
from pathlib import Path
import re
import subprocess

OUT = Path(__file__).resolve().parent
QUERIES = {
    "count_star": "SELECT COUNT(*) FROM hits_pax",
    "filtered_count_sum": "SELECT COUNT(*), SUM(AdvEngineID) FROM hits_pax WHERE AdvEngineID <> 0",
    "count_sum": "SELECT COUNT(*), SUM(AdvEngineID) FROM hits_pax",
    "count_text": "SELECT COUNT(SearchPhrase) FROM hits_pax",
    "minmax_date": "SELECT MIN(EventDate), MAX(EventDate) FROM hits_pax",
    "minmax_int8": "SELECT MIN(UserID), MAX(UserID) FROM hits_pax",
    "avg_fallback": "SELECT AVG(UserID) FROM hits_pax",
    "mixed_types": "SELECT COUNT(*), COUNT(txt), COUNT(d), COUNT(big), SUM(small), MIN(big), MAX(big), MIN(d), MAX(d) FROM vec_velox_cases",
    "filtered_nulls": "SELECT COUNT(*), COUNT(txt), SUM(small), MIN(big), MAX(big) FROM vec_velox_cases WHERE id >= 2",
    "empty_result": "SELECT COUNT(*), COUNT(txt), COUNT(d), COUNT(big), SUM(small), MIN(big), MAX(big), MIN(d), MAX(d) FROM vec_velox_cases WHERE id < 0",
    "empty_hits": "SELECT COUNT(*), MIN(UserID), MAX(UserID) FROM hits_pax WHERE UserID < 0",
}
STOCK_PLANS = {"filtered_nulls", "empty_result"}


def psql(sql):
    result = subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"],
        input=sql, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    return result.returncode, result.stdout


def main():
    rows = []
    outputs = {}
    with (OUT / "timings.csv").open("w", newline="") as target, \
         (OUT / "plans.txt").open("w") as plans:
        writer = csv.writer(target)
        writer.writerow(["query", "engine", "run", "milliseconds"])
        for name, query in QUERIES.items():
            for engine in ("native", "velox"):
                prefix = (
                    "SET client_min_messages=WARNING;SET timezone=UTC;"
                    "SET DateStyle='ISO,MDY';SET optimizer=off;"
                    "SET vec_exec.mode=on;SET pax.enable_sparse_filter=on;"
                    f"SET vec_exec.engine={engine};"
                )
                rc, output = psql(prefix + query + ";")
                outputs[(name, engine)] = {"success": rc == 0, "output": output}
                plan_rc, plan = psql(
                    prefix + "EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF) " + query + ";")
                plans.write(f"\n{name} engine={engine}\n{plan}\n")
                engines = set(re.findall(r"Kernel Engine: (native|velox)", plan))
                if plan_rc != 0:
                    raise RuntimeError(f"EXPLAIN failed for {name}/{engine}:\n{plan}")
                if engine == "velox" and name in STOCK_PLANS:
                    if "Custom Scan (Vectorized Region)" in plan or engines:
                        raise RuntimeError(f"expected stock plan for {name}\n{plan}")
                elif engine == "velox":
                    expected = "native" if name == "avg_fallback" else "velox"
                    if engines != {expected}:
                        raise RuntimeError(f"unexpected engines for {name}: {engines}\n{plan}")
                if rc != 0:
                    continue
                timed = prefix + "\\timing on\n" + ";\n".join([query] * 5) + ";\n"
                rc, timing_output = psql(timed)
                times = [float(value) for value in re.findall(
                    r"^Time: ([\d.]+) ms", timing_output, re.M)]
                if rc != 0 or len(times) != 5:
                    outputs[(name, engine)]["timing_error"] = timing_output
                    continue
                for run, value in enumerate(times, 1):
                    rows.append({"query": name, "engine": engine, "run": run,
                                 "milliseconds": value})
                    writer.writerow([name, engine, run, value])
                target.flush()
            print(f"{name} complete", flush=True)

    (OUT / "results.json").write_text(json.dumps([
        {"query": name, "engine": engine, **result}
        for (name, engine), result in outputs.items()
    ], indent=2))

    lines = [
        "# Native versus Velox aggregate experiment",
        "",
        "All queries ran through Odyssey with the Postgres planner and the current PAX scan. Each engine had five same-session executions. Hot is the minimum of runs two through five. Engine objects are opened during every execution; process-wide Velox registration was warmed by the preceding correctness checks.",
        "",
        "| Query | Native hot (ms) | Velox hot (ms) | Native/Velox | Output match |",
        "| --- | ---: | ---: | ---: | :---: |",
    ]
    for name in QUERIES:
        native = [row for row in rows if row["query"] == name and row["engine"] == "native"]
        velox = [row for row in rows if row["query"] == name and row["engine"] == "velox"]
        if not native or not velox:
            lines.append(f"| {name} | ERROR | ERROR | — | NO |")
            continue
        native_hot = min(row["milliseconds"] for row in native[1:])
        velox_hot = min(row["milliseconds"] for row in velox[1:])
        match = outputs[(name, "native")]["output"] == outputs[(name, "velox")]["output"]
        if not match:
            raise AssertionError(f"native/Velox output mismatch: {name}")
        lines.append(f"| {name} | {native_hot:.3f} | {velox_hot:.3f} | {native_hot / velox_hot:.2f}x | yes |")
    supported = [name for name in QUERIES if name not in STOCK_PLANS and name != "avg_fallback"]
    native_hot = {name: min(row["milliseconds"] for row in rows
                            if row["query"] == name and row["engine"] == "native" and row["run"] > 1)
                  for name in supported}
    velox_hot = {name: min(row["milliseconds"] for row in rows
                           if row["query"] == name and row["engine"] == "velox" and row["run"] > 1)
                 for name in supported}
    ratios = [native_hot[name] / velox_hot[name] for name in supported]
    geomean = math.exp(sum(math.log(value) for value in ratios) / len(ratios))
    winners = ", ".join(f"`{name}`" for name, ratio in zip(supported, ratios) if ratio > 1)
    lines.extend([
        "",
        f"Across the {len(supported)} actual Velox cases, the geometric-mean native/Velox ratio is **{geomean:.2f}x**; Velox takes **{1 / geomean:.2f}x** the native time. Cases favoring Velox in this run: {winners or 'none'}.",
    ])
    lines.extend([
        "",
        "`avg_fallback` contains an unsupported PostgreSQL wide-integer average and therefore uses the native aggregate as a whole. `filtered_nulls` and `empty_result` use stock one-phase plans on the small table. `empty_hits` exercises an empty selection through Velox on the large table.",
        "",
        "Raw samples are in `timings.csv`; full outputs and errors are in `results.json`; `plans.txt` records the actual kernel selected by `EXPLAIN ANALYZE`.",
    ])
    (OUT / "RESULTS.md").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))


if __name__ == "__main__":
    main()
