#!/usr/bin/env python3
import argparse
import json
from pathlib import Path
import subprocess

OUT = Path(__file__).resolve().parent
QUERIES = [query.strip() for query in (OUT / "queries.sql").read_text().split(";\n") if query.strip()]
TIE_QUERIES = {
    "q11": QUERIES[10].replace("ORDER BY u DESC LIMIT 10", "ORDER BY u DESC, MobilePhoneModel LIMIT 10"),
    "q18": QUERIES[17].replace("LIMIT 10", "ORDER BY UserID, SearchPhrase LIMIT 10"),
    "q19": QUERIES[18].replace("ORDER BY COUNT(*) DESC LIMIT 10", "ORDER BY COUNT(*) DESC, UserID, m, SearchPhrase LIMIT 10"),
    "q32": QUERIES[31].replace("ORDER BY c DESC LIMIT 10", "ORDER BY c DESC, WatchID, ClientIP LIMIT 10"),
    "q33": QUERIES[32].replace("ORDER BY c DESC LIMIT 10", "ORDER BY c DESC, WatchID, ClientIP LIMIT 10"),
    "q39": QUERIES[38].replace("ORDER BY PageViews DESC LIMIT 10", "ORDER BY PageViews DESC, URL LIMIT 10"),
    "q40": QUERIES[39].replace("ORDER BY PageViews DESC LIMIT 10", "ORDER BY PageViews DESC, TraficSourceID, SearchEngineID, AdvEngineID, Src, Dst LIMIT 10"),
    "q41": QUERIES[40].replace("ORDER BY PageViews DESC LIMIT 10", "ORDER BY PageViews DESC, URLHash, EventDate LIMIT 10"),
}


def psql(sql):
    result = subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"], input=sql, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if result.returncode:
        raise RuntimeError(f"{sql}\n{result.stdout}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, default=OUT)
    parser.add_argument("--table", default="hits_pax")
    args = parser.parse_args()
    tie_queries = {name: query.replace("hits_pax", args.table)
                   for name, query in TIE_QUERIES.items()}
    output_dir = args.output.resolve()
    output_dir.mkdir(parents=True, exist_ok=True)

    results = []
    for name, query in tie_queries.items():
        for planner in ("off", "on"):
            outputs = []
            for mode in ("off", "on"):
                outputs.append(psql(
                    "SET client_min_messages=WARNING;SET timezone=UTC;"
                    "SET DateStyle='ISO,MDY';"
                    f"SET optimizer={planner};SET vec_exec.mode={mode};" + query
                ))
            results.append({
                "query": name, "planner": planner,
                "exact_match": outputs[0] == outputs[1],
                "stock_output": outputs[0], "vector_output": outputs[1],
                "deterministic_query": query,
            })
            if outputs[0] != outputs[1]:
                raise AssertionError(f"deterministic mismatch: {name}, planner={planner}")
        print(f"{name} deterministic check passed", flush=True)
    (output_dir / "deterministic-results.json").write_text(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
