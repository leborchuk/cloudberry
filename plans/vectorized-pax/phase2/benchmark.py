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
    ("phase2", "hits-q2", "SELECT sum(advengineid),count(*),avg(resolutionwidth) FROM public.hits_pax"),
    ("phase2", "hits-q3", "SELECT avg(userid) FROM public.hits_pax"),
    ("phase2", "hits-q6", "SELECT min(resolutionwidth),max(resolutionwidth) FROM public.hits_pax"),
    ("phase2", "lineitem-agg", "SELECT count(l_partkey),avg(l_orderkey),sum(l_orderkey),min(l_shipdate),max(l_shipdate) FROM public.lineitem_sf10_pax"),
    ("phase3", "hits-q1", "SELECT count(*) FROM public.hits_pax WHERE advengineid <> 0"),
    ("phase3", "hits-selective", "SELECT count(*),avg(userid) FROM public.hits_pax WHERE counterid=62 AND eventdate BETWEEN DATE '2013-01-01' AND DATE '2013-12-31'"),
    ("phase4", "hits-region", "SELECT regionid,count(*),avg(userid) FROM public.hits_pax GROUP BY regionid ORDER BY regionid NULLS FIRST"),
    ("phase4", "hits-url", "SELECT url,count(*) AS c,avg(userid) FROM public.hits_pax GROUP BY url ORDER BY c DESC,url LIMIT 10"),
    ("phase5", "hits-watchid", "SELECT * FROM public.hits_pax ORDER BY watchid DESC LIMIT 10"),
    ("phase5", "hits-multikey", "SELECT * FROM public.hits_pax ORDER BY eventtime DESC,userid ASC,watchid DESC LIMIT 10"),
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
