#!/usr/bin/env python3
import csv
from pathlib import Path
import re
import statistics
import subprocess

OUT = Path(__file__).resolve().parent / "laptop"
OUT.mkdir(parents=True, exist_ok=True)
RUNS = 7
QUERIES = [
    ("distinct", "hits-q4", "SELECT count(DISTINCT userid) FROM public.hits_pax"),
    ("distinct", "hits-q5", "SELECT count(DISTINCT searchphrase) FROM public.hits_pax"),
    ("expression", "hits-length-agg", "SELECT min(length(url)),max(length(url)),avg(length(url)) FROM public.hits_pax"),
    ("expression", "hits-length-group", "SELECT length(url),count(*) AS c FROM public.hits_pax GROUP BY length(url) ORDER BY c DESC LIMIT 10"),
    ("expression", "hits-date-group", "SELECT date_trunc('day',eventtime),count(*) AS c FROM public.hits_pax GROUP BY date_trunc('day',eventtime) ORDER BY c DESC LIMIT 10"),
    ("expression", "hits-regex-group", "SELECT regexp_replace(url,'^https?://([^/]+)/.*$','\\1'),count(*) AS c FROM public.hits_pax GROUP BY 1 ORDER BY c DESC LIMIT 10"),
    ("topk", "hits-length-topk", "SELECT * FROM public.hits_pax ORDER BY length(url) DESC,watchid ASC LIMIT 10"),
    ("topk", "hits-date-topk", "SELECT * FROM public.hits_pax ORDER BY date_trunc('day',eventtime) DESC,watchid ASC LIMIT 10"),
]


def psql(sql):
    result = subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"], input=sql, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if result.returncode:
        raise RuntimeError(f"{sql}\n{result.stdout}")
    return result.stdout


def main():
    with (OUT / "timings.csv").open("w", newline="") as timing_file, \
         (OUT / "plans.txt").open("w") as plans:
        writer = csv.writer(timing_file)
        writer.writerow(["phase", "query", "planner", "mode", "run", "milliseconds"])
        for phase, name, query in QUERIES:
            for planner in ("off", "on"):
                for mode in ("off", "on"):
                    prefix = f"SET optimizer={planner};SET vec_exec.mode={mode};"
                    plans.write(f"\n{phase} {name} optimizer={planner} vec_exec.mode={mode}\n")
                    plans.write(psql(prefix + "EXPLAIN (COSTS OFF) " + query))
                    result = psql(prefix + query)
                    other = "on" if mode == "off" else "off"
                    alternate = psql(f"SET optimizer={planner};SET vec_exec.mode={other};" + query)
                    if result != alternate:
                        raise AssertionError(f"result mismatch for {name}, planner={planner}")
                    output = psql(prefix + "\\timing on\n" + ";\n".join([query] * RUNS) + ";\n")
                    times = [float(value) for value in re.findall(r"^Time: ([\d.]+) ms", output, re.M)]
                    if len(times) != RUNS:
                        raise RuntimeError(f"expected {RUNS} timings for {name}: {output}")
                    for run, value in enumerate(times, 1):
                        writer.writerow([phase, name, planner, mode, run, value])
                    timing_file.flush()

    with (OUT / "timings.csv").open() as source, (OUT / "summary.csv").open("w", newline="") as target:
        groups = {}
        for row in csv.DictReader(source):
            key = (row["phase"], row["query"], row["planner"], row["mode"])
            groups.setdefault(key, []).append(float(row["milliseconds"]))
        writer = csv.writer(target)
        writer.writerow(["phase", "query", "planner", "mode", "median_ms", "min_ms", "max_ms"])
        for key, values in groups.items():
            measured = values[1:]
            writer.writerow([*key, f"{statistics.median(measured):.3f}", f"{min(measured):.3f}", f"{max(measured):.3f}"])


if __name__ == "__main__":
    main()
