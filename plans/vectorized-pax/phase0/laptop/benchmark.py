#!/usr/bin/env python3
"""Load identical datasets and measure exact counts via psql."""
import csv
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time

OUT = Path(__file__).resolve().parent
INPUT = Path(os.environ.get("PHASE0_INPUT", "/tmp/cb-phase0/input"))
FORMATS = {
    "heap": ("heap", ""),
    "ao": ("ao_row", "WITH (compresstype=zstd, compresslevel=1)"),
    "aoco": ("ao_column", "WITH (compresstype=zstd, compresslevel=1)"),
    "pax": ("pax", "WITH (compresstype=zstd, compresslevel=1)"),
}
LINEITEM = """l_orderkey bigint, l_partkey integer, l_suppkey integer,
l_linenumber integer, l_quantity numeric(15,2), l_extendedprice numeric(15,2),
l_discount numeric(15,2), l_tax numeric(15,2), l_returnflag character(1),
l_linestatus character(1), l_shipdate date, l_commitdate date,
l_receiptdate date, l_shipinstruct character(25), l_shipmode character(10),
l_comment varchar(44)"""


def psql(sql):
    result = subprocess.run(
        ["psql", "-XAt", "-v", "ON_ERROR_STOP=1"], input=sql, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if result.returncode:
        raise RuntimeError(f"{sql}\n{result.stdout}")
    return result.stdout


def timed(sql):
    return [float(ms) for ms in re.findall(r"^Time: ([\d.]+) ms", sql, re.M)]


def load(dataset, source, columns, key, delimiter):
    with (OUT / "load.tsv").open("a") as log:
        for name, (method, options) in FORMATS.items():
            table = f"{dataset}_{name}".replace("-", "_")
            psql(f"CREATE TABLE {table} ({columns}) USING {method} {options} DISTRIBUTED BY ({key});")
            start = time.monotonic()
            result = psql(f"\\copy {table} FROM '{source}' WITH (DELIMITER E'{delimiter}')\n")
            elapsed = time.monotonic() - start
            psql(f"VACUUM ANALYZE {table};")
            size = psql(f"SELECT pg_total_relation_size('{table}');").strip()
            copied = re.search(r"^COPY (\d+)$", result, re.M)
            if copied is None:
                raise RuntimeError(result)
            log.write(f"{table}\tCOPY {copied[1]}\t{elapsed:.3f}\t{size}\n")
            log.flush()


def measure(datasets):
    tables = [f"{dataset}_{fmt}".replace("-", "_") for dataset in datasets for fmt in FORMATS]
    tests = [(table, f"SELECT count(*) FROM {table};") for table in tables]
    tests.extend([("constant", "SELECT 1;"), ("empty_pax", "SELECT count(*) FROM empty_pax;")])
    with (OUT / "timings.csv").open("w") as raw, (OUT / "plans.txt").open("w") as plans, \
         (OUT / "summary.csv").open("w") as summary:
        detail = csv.writer(raw)
        detail.writerow(["planner", "case", "session", "run", "ms"])
        stats = csv.writer(summary)
        stats.writerow(["planner", "case", "session", "n", "median_ms", "min_ms", "max_ms"])
        for planner in ("off", "on"):
            for name, sql in tests:
                prefix = f"SET optimizer={planner}; SET optimizer_trace_fallback=on;\n"
                plans.write(f"\n--- optimizer={planner} {name} ---\n")
                plans.write(psql(prefix + f"EXPLAIN (ANALYZE, BUFFERS, TIMING OFF) {sql}\n"))
                output = psql(prefix + "\\timing on\n" + (sql + "\n") * 7)
                samples = timed(output)
                if len(samples) != 7:
                    raise RuntimeError(output)
                for run, ms in enumerate(samples, 1):
                    detail.writerow([planner, name, "same", run, ms])
                batches = {"same": samples[1:]}
                if name in ("constant", "empty_pax"):
                    first = [timed(psql(prefix + "\\timing on\n" + sql + "\n"))[0]
                             for _ in range(7)]
                    for run, ms in enumerate(first, 1):
                        detail.writerow([planner, name, "fresh", run, ms])
                    batches["fresh"] = first[1:]
                for label, values in batches.items():
                    stats.writerow([planner, name, label, len(values),
                                    statistics.median(values), min(values), max(values)])
                raw.flush()
                plans.flush()
                summary.flush()


if __name__ == "__main__":
    action, *datasets = sys.argv[1:]
    if action == "load":
        for dataset in datasets:
            if dataset == "hits":
                ddl = (INPUT / "hits-ddl.sql").read_text()
                columns = ddl.split("CREATE TABLE hits", 1)[1].split(")\nwith", 1)[0].strip()[1:]
                load(dataset, INPUT / "hits-1m.tsv", columns, "userid", r"\t")
            else:
                load(dataset, INPUT / f"{dataset}.tbl", LINEITEM, "l_orderkey", "|")
    elif action == "measure":
        psql("CREATE TABLE IF NOT EXISTS empty_pax (id integer) USING pax DISTRIBUTED BY (id);")
        measure(datasets)
