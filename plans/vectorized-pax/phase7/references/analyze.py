#!/usr/bin/env python3
import csv
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parent
MACHINES = ("c8g.metal-48xl", "c6a.4xlarge")


def load(system, machine):
    document = json.loads((ROOT / f"{system}-{machine}.json").read_text())
    assert len(document["result"]) == 43
    return document, [min(runs[1:]) for runs in document["result"]]


rows = []
lines = [
    "# Published DataFusion and Velox ClickBench references",
    "",
    "Source: ClickHouse/ClickBench commit `09dbf7cc0e4aa0ca56a3ef2ea6194d335741f272`, results dated 2026-12-12. Each hot time is the minimum of runs two and three on the full 99,997,497-row Parquet dataset. DataFusion 54.0.0 and Velox through Axiom query a single Parquet file in place. Velox uses Axiom commit `717cf92d970bae3e2803abaacf987345cfb01a2b` and Velox `3221d03fc546a290c01b6a511068f7d8bc148365`.",
    "",
    "These are same-machine references, not measurements of the Cloudberry extension. The local suite uses a one-million-row PAX subset, so absolute local and published times must not be compared directly.",
    "",
]
for machine in MACHINES:
    ch_doc, ch = load("clickhouse", machine)
    df_doc, df = load("datafusion", machine)
    vx_doc, vx = load("velox", machine)
    for index in range(43):
        rows.append({
            "machine": machine,
            "query": f"q{index + 1:02d}",
            "clickhouse_hot_s": f"{ch[index]:.6f}",
            "datafusion_hot_s": f"{df[index]:.6f}",
            "velox_hot_s": f"{vx[index]:.6f}",
            "datafusion_vs_clickhouse": f"{(df[index] + 0.010) / (ch[index] + 0.010):.6f}",
            "velox_vs_clickhouse": f"{(vx[index] + 0.010) / (ch[index] + 0.010):.6f}",
            "velox_vs_datafusion": f"{(vx[index] + 0.010) / (df[index] + 0.010):.6f}",
        })
    df_ratios = [(df[index] + 0.010) / (ch[index] + 0.010) for index in range(43)]
    vx_ratios = [(vx[index] + 0.010) / (ch[index] + 0.010) for index in range(43)]
    direct = [(vx[index] + 0.010) / (df[index] + 0.010) for index in range(43)]
    geomean = lambda values: math.exp(sum(map(math.log, values)) / len(values))
    lines.extend([
        f"## {machine}",
        "",
        "| System | Hot total (s) | Geometric mean vs ClickHouse | Queries within 2x ClickHouse |",
        "| --- | ---: | ---: | ---: |",
        f"| ClickHouse | {sum(ch):.3f} | 1.000x | 43/43 |",
        f"| DataFusion | {sum(df):.3f} | {geomean(df_ratios):.2f}x | {sum(value <= 2 for value in df_ratios)}/43 |",
        f"| Velox/Axiom | {sum(vx):.3f} | {geomean(vx_ratios):.2f}x | {sum(value <= 2 for value in vx_ratios)}/43 |",
        "",
        f"Velox/Axiom is **{geomean(direct):.2f}x DataFusion** by geometric-mean per-query hot-time ratio, including the official 10 ms smoothing constant. DataFusion is faster on {sum(df[index] < vx[index] for index in range(43))}/43 queries.",
        "",
        "| Query | ClickHouse (s) | DataFusion (s) | Velox (s) | DataFusion/CH | Velox/CH | Velox/DF |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ])
    for index in range(43):
        lines.append(
            f"| q{index + 1:02d} | {ch[index]:.3f} | {df[index]:.3f} | {vx[index]:.3f} | "
            f"{df_ratios[index]:.2f}x | {vx_ratios[index]:.2f}x | {direct[index]:.2f}x |"
        )
    lines.append("")

with (ROOT / "comparison.csv").open("w", newline="") as target:
    writer = csv.DictWriter(target, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)

spark_docs = {name: load(name, "c6a.4xlarge")
              for name in ("spark", "spark-comet", "spark-gluten", "spark-velox")}
spark_rows = []
for index in range(43):
    spark_rows.append({
        "query": f"q{index + 1:02d}",
        **{name: f"{values[1][index]:.6f}" for name, values in spark_docs.items()},
    })
with (ROOT / "spark-comparison.csv").open("w", newline="") as target:
    writer = csv.DictWriter(target, fieldnames=spark_rows[0].keys())
    writer.writeheader()
    writer.writerows(spark_rows)

lines.extend([
    "## Existing Spark integrations on c6a.4xlarge",
    "",
    "Spark and Spark-Comet results are dated 2026-05-11; Spark-Velox is dated 2026-05-10. These runs include JVM planning and Spark integration overhead and should be read separately from the embedded-engine results above.",
    "",
    "| System | Hot total (s) | Geometric mean vs ClickHouse | Geometric mean vs stock Spark |",
    "| --- | ---: | ---: | ---: |",
])
_, spark_base = spark_docs["spark"]
_, spark_ch = load("clickhouse", "c6a.4xlarge")
for name, (document, values) in spark_docs.items():
    ch_ratios = [(values[index] + 0.010) / (spark_ch[index] + 0.010) for index in range(43)]
    spark_ratios = [(values[index] + 0.010) / (spark_base[index] + 0.010) for index in range(43)]
    geomean = lambda items: math.exp(sum(map(math.log, items)) / len(items))
    lines.append(f"| {document['system']} | {sum(values):.3f} | {geomean(ch_ratios):.2f}x | {geomean(spark_ratios):.2f}x |")

lines.extend([
    "",
    "Spark-Gluten and Spark-Velox use Velox; Spark-Comet uses DataFusion. Per-query hot times are in `spark-comparison.csv`.",
])

lines.extend([
    "## Sources and interpretation",
    "",
    "- [DataFusion benchmark directory](https://github.com/ClickHouse/ClickBench/tree/main/datafusion): raw results for [c8g.metal-48xl](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c8g.metal-48xl.json) and [c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/datafusion/results/20261212/c6a.4xlarge.json).",
    "- [Velox/Axiom benchmark directory](https://github.com/ClickHouse/ClickBench/tree/main/velox): raw results for [c8g.metal-48xl](https://github.com/ClickHouse/ClickBench/blob/main/velox/results/20261212/c8g.metal-48xl.json) and [c6a.4xlarge](https://github.com/ClickHouse/ClickBench/blob/main/velox/results/20261212/c6a.4xlarge.json).",
    "- [Spark accelerator methodology](https://github.com/ClickHouse/ClickBench/blob/main/spark/README-accelerators.md): raw results for [Spark-Comet](https://github.com/ClickHouse/ClickBench/blob/main/spark-comet/results/20260511/c6a.4xlarge.json), [Spark-Gluten-on-Velox](https://github.com/ClickHouse/ClickBench/blob/main/spark-gluten/results/20260511/c6a.4xlarge.json), and [Spark-Velox](https://github.com/ClickHouse/ClickBench/blob/main/spark-velox/results/20260510/c6a.4xlarge.json) on c6a.4xlarge.",
    "- [ClickHouse benchmark rules](https://github.com/ClickHouse/ClickBench#results-usage-and-scoreboards) define hot runs and the 10 ms ratio smoothing.",
    "",
    "DataFusion is the stronger published execution reference. Velox/Axiom includes SQL parsing, optimization, and execution, but excludes process startup; DataFusion follows the same embedded-CLI timing approach. The published Velox result does not support a hypothesis that replacing native kernels with Velox will automatically improve Cloudberry. Any local engine experiment should compare identical Arrow input, aggregate semantics, and single-threaded execution before considering integration cost.",
])
(ROOT / "RESULTS.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
