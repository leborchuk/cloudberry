#!/usr/bin/env python3
import argparse
import os
from pathlib import Path
import random
import subprocess


def psql(sql):
    result = subprocess.run(
        ["psql", "-XqAt", "-v", "ON_ERROR_STOP=1"],
        input=sql,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    if result.returncode:
        raise RuntimeError(f"{sql}\n{result.stdout}")
    return result.stdout


def compare(table, query):
    references = {}
    for optimizer in ("off", "on"):
        for mode in ("off", "on"):
            result = psql(
                "SET client_min_messages=WARNING;"
                f"SET optimizer={optimizer};SET vec_exec.mode={mode};" + query
            )
            if optimizer not in references:
                references[optimizer] = result
            elif result != references[optimizer]:
                raise AssertionError(
                    f"optimizer={optimizer}, vec_exec.mode={mode}\n"
                    f"query={query}\nexpected={references[optimizer]}\nactual={result}"
                )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iterations", type=int, default=10)
    parser.add_argument("--seed", type=int, default=20261211)
    args = parser.parse_args()
    parquet = Path("/tmp/cb-vectorized-parquet-fuzz.parquet")
    psql("CREATE EXTENSION IF NOT EXISTS datalake_fdw_test CASCADE;")

    for iteration in range(args.iterations):
        rng = random.Random(args.seed + iteration)
        table = f"public.vec_fuzz_{iteration}"
        psql(f"DROP TABLE IF EXISTS {table};")
        psql(
            f"CREATE TABLE {table}(id int4, s int2, b int8, f4 float4, "
            "f8 float8, d date, ts timestamp, k int4, t text COLLATE \"C\") "
            "USING pax DISTRIBUTED BY(id);"
        )
        psql(
            f"INSERT INTO {table} "
            "SELECT i, CASE WHEN i%7=0 THEN NULL ELSE (i%201-100)::int2 END, "
            "CASE WHEN i%11=0 THEN NULL ELSE (i-100)::int8*1000000000 END, "
            "CASE WHEN i%13=0 THEN NULL ELSE (i%29)::float4/3 END, "
            "CASE WHEN i%5=0 THEN NULL ELSE (i%31)::float8/4 END, "
            "CASE WHEN i%3=0 THEN NULL ELSE date '1999-12-31'+i%100 END, "
            "CASE WHEN i%4=0 THEN NULL ELSE timestamp '2000-01-01'+i*interval '1 second' END, "
            "CASE WHEN i%17=0 THEN NULL ELSE i%41 END, "
            "CASE WHEN i%19=0 THEN NULL ELSE 'key-'||(i%13) END "
            "FROM generate_series(1,500)i;"
        )
        threshold = rng.randrange(20, 450)
        in_value = rng.randrange(-100, 100)
        like_value = rng.randrange(0, 13)
        queries = [
            f"SELECT count(*),count(s),avg(s),sum(s),min(s),max(s),"
            f"avg(b),sum(b),min(b),max(b),min(d),max(d),min(ts),max(ts) FROM {table};",
            f"SELECT count(f4),avg(f4),round(sum(f4)::numeric,2),min(f4),max(f4),"
            f"avg(f8),round(sum(f8)::numeric,2),min(f8),max(f8) FROM {table};",
            f"SELECT count(*),avg(id),sum(b) FROM {table} "
            f"WHERE id <> {threshold} AND s IN ({in_value},0,NULL);",
            f"SELECT count(*) FROM {table} WHERE t LIKE '%key-{like_value}%';",
            f"SELECT count(*) FROM {table} WHERE d >= DATE '2000-01-31' "
            f"OR (d IS NULL AND id < {threshold});",
            f"SELECT k,t,count(*),avg(id),sum(b),min(d),max(ts) FROM {table} "
            "WHERE id>=10 GROUP BY k,t ORDER BY k,t;",
            f"SELECT id,t,b FROM {table} WHERE id>={threshold} "
            "ORDER BY f8 DESC NULLS FIRST,id ASC LIMIT 7;",
            f"SELECT count(DISTINCT id),count(DISTINCT s),count(DISTINCT k),"
            f"count(DISTINCT t) FROM {table};",
            f"SELECT min(length(t)),max(length(t)),avg(length(t)),"
            f"min(date_trunc('day',ts)),max(date_trunc('day',ts)) FROM {table};",
            f"SELECT count(DISTINCT length(t)) FROM {table};",
            f"SELECT length(t),count(*),avg(id) FROM {table} "
            "GROUP BY length(t) ORDER BY length(t);",
            f"SELECT id,t FROM {table} ORDER BY length(t) DESC,id ASC LIMIT 7;",
        ]
        for query in queries:
            compare(table, query)

        if parquet.exists():
            parquet.unlink()
        psql(
            "SELECT datalake_parquet_write("
            f"'{parquet}','SELECT b FROM {table}',0,'none');"
        )
        compare(
            table,
            f"SELECT count(b),avg(b),sum(b),min(b),max(b) FROM {table};",
        )
        native = psql(
            "SELECT * FROM datalake_parquet_vec_agg("
            f"'{parquet}',1) AS t(count bigint,avg numeric,sum numeric,min bigint,max bigint);"
        )
        stock = psql(f"SELECT count(b),avg(b),sum(b),min(b),max(b) FROM {table};")
        if native != stock:
            raise AssertionError(f"Parquet mismatch: stock={stock!r}, native={native!r}")
        psql(f"DROP TABLE {table};")

    if parquet.exists():
        parquet.unlink()
    print(f"vector fuzz passed: {args.iterations} iterations, {args.iterations * 12} PAX query shapes plus Parquet")


if __name__ == "__main__":
    main()
