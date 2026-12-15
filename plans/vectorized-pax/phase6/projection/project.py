#!/usr/bin/env python3
import csv
import json
import math
from pathlib import Path

OUT = Path(__file__).resolve().parent
CLICKBENCH = OUT.parent / "clickbench"


def geomean(values):
    return math.exp(sum(math.log(value) for value in values) / len(values))


def hot(result):
    return min(result[1:])


cloudberry = json.loads((OUT / "published-cloudberry.json").read_text())
clickhouse = json.loads((OUT / "published-clickhouse.json").read_text())
with (CLICKBENCH / "summary.csv").open() as source:
    local = {}
    for row in csv.DictReader(source):
        local[(row["query"], row["planner"], row["mode"])] = float(row["hot_ms"])

plans_text = (CLICKBENCH / "plans.txt").read_text()
plans = {}
for section in plans_text.split("\nq"):
    if not section.strip():
        continue
    header, *plan_lines = section.splitlines()
    name, planner_text, mode_text = header.split(" ")
    plans[("q" + name, planner_text.split("=")[1], mode_text.split("=")[1])] = "\n".join(plan_lines)

rows = []
for index in range(1, 44):
    query = f"q{index:02d}"
    cb = hot(cloudberry["result"][index - 1])
    ch = hot(clickhouse["result"][index - 1])
    candidates = []
    for planner in ("off", "on"):
        plan = plans[(query, planner, "on")]
        active = "VecAgg(" in plan or "VecTopK" in plan
        if active:
            stock = local[(query, planner, "off")]
            vector = local[(query, planner, "on")]
            candidates.append((stock / vector, planner))
    speedup, planner = max(candidates, default=(1.0, "stock"))
    projected = cb / speedup
    target = 2.0 * ch
    rows.append({
        "query": query,
        "cloudberry_hot_s": cb,
        "clickhouse_hot_s": ch,
        "target_2x_s": target,
        "planner": planner,
        "measured_speedup": speedup,
        "projected_hot_s": projected,
        "additional_speedup_needed": max(1.0, projected / target),
        "stock_speedup_needed": cb / target,
        "meets_2x": projected <= target,
    })

with (OUT / "per-query.csv").open("w", newline="") as target:
    fields = list(rows[0])
    writer = csv.DictWriter(target, fieldnames=fields)
    writer.writeheader()
    writer.writerows(rows)

load_ratio = cloudberry["load_time"] / clickhouse["load_time"]
size_ratio = cloudberry["data_size"] / clickhouse["data_size"]
baseline_hot = geomean([(0.01 + hot(cb)) / (0.01 + hot(ch))
                        for cb, ch in zip(cloudberry["result"], clickhouse["result"])])
baseline_cold = geomean([(0.01 + cb[0]) / (0.01 + hot(ch))
                         for cb, ch in zip(cloudberry["result"], clickhouse["result"])])
projected_hot_values = []
projected_cold_values = []
for index, row in enumerate(rows):
    ch = row["clickhouse_hot_s"]
    projected_hot_values.append((0.01 + row["projected_hot_s"]) / (0.01 + ch))
    projected_cold = cloudberry["result"][index][0] / row["measured_speedup"]
    projected_cold_values.append((0.01 + projected_cold) / (0.01 + ch))
projected_hot = geomean(projected_hot_values)
projected_cold = geomean(projected_cold_values)

def combined(hot_score, cold_score):
    return (hot_score ** 0.6) * (cold_score ** 0.2) * (load_ratio ** 0.1) * (size_ratio ** 0.1)

summary = {
    "queries_meeting_2x": sum(row["meets_2x"] for row in rows),
    "load_time_ratio": load_ratio,
    "data_size_ratio": size_ratio,
    "baseline_hot_ratio": baseline_hot,
    "projected_hot_ratio": projected_hot,
    "baseline_cold_ratio": baseline_cold,
    "projected_cold_ratio": projected_cold,
    "baseline_combined": combined(baseline_hot, baseline_cold),
    "projected_combined": combined(projected_hot, projected_cold),
    "cold_assumption": "the measured hot speedup is also applied to the published cold time",
}
(OUT / "summary.json").write_text(json.dumps(summary, indent=2))

def required_work(index):
    if index <= 4:
        return "dispatch/gang overhead; aggregate kernels"
    if index <= 6:
        return "bounded exact distinct"
    if index == 7:
        return "dispatch overhead; grouped aggregate"
    if index <= 19:
        return "bounded grouped/distinct; string keys"
    if index == 20:
        return "collation-correct LIKE; filtered aggregate"
    if index <= 22:
        return "LIKE; text min/max; string grouping"
    if index <= 26:
        return "fused filter/top-k; late materialization"
    if index <= 28:
        return "shared expressions; regex; string grouping"
    if index == 29:
        return "arithmetic projection; 90-sum kernels"
    if index <= 36:
        return "bounded grouped/string/arithmetic keys"
    return "preserve selective paths; grouped filters/offsets"


lines = [
    "# Projection against published Cloudberry and ClickHouse results",
    "",
    "This is a scenario projection, not a full-scale measurement. Published Cloudberry hot times are divided by the best local speedup only when the current plan contains `VecAgg` or `VecTopK`; all stock-plan shapes use 1.0x. The target is `2 * ClickHouse hot time` on c8g.metal-48xl.",
    "",
    "Sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json), [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json), and the post-review local full suite.",
    "",
    "| Query | Published CB (s) | Projected (s) | ClickHouse (s) | Additional speedup to 2x | Active path | Required work |",
    "| --- | ---: | ---: | ---: | ---: | --- | --- |",
]
for index, row in enumerate(rows, 1):
    lines.append(
        f"| {row['query']} | {row['cloudberry_hot_s']:.3f} | {row['projected_hot_s']:.3f} | "
        f"{row['clickhouse_hot_s']:.3f} | {row['additional_speedup_needed']:.2f}x | {row['planner']} | {required_work(index)} |"
    )
lines.extend([
    "",
    "## Score projection",
    "",
    f"- Queries at or below 2x ClickHouse: **{summary['queries_meeting_2x']}/43**.",
    f"- Hot geometric-mean ratio: **{baseline_hot:.2f}x -> {projected_hot:.2f}x**.",
    f"- Combined ratio: **{summary['baseline_combined']:.2f}x -> {summary['projected_combined']:.2f}x**.",
    f"- Load time ratio: **{load_ratio:.2f}x**; data-size ratio: **{size_ratio:.2f}x**.",
    "- The projected cold score applies each active query's measured hot speedup to its published cold time. Load time and data size stay at the published Cloudberry values because PAX load and size were not measured here.",
    "",
    "## Priority order",
    "",
    "1. **Fixed query overhead:** q01 and q20 remain 32.5x and 62.5x away even before considering most kernels. Measure and reduce gang creation, dispatch, Motion startup, and fresh-session costs. A pooler belongs in a separately declared tuned entry if the benchmark rules allow it.",
    "2. **Closest queries:** q41 needs 1.59x; q02 needs 2.44x; q39 and q42 need 2.29x; q43 needs 2.82x; q03 needs 3.66x. These are the first candidates for targeted profiling.",
    "3. **Grouped and distinct queries:** q05-q19 and q30-q36 need exact, memory-bounded grouping and distinct execution, cheaper string keys, and no added aggregation stages. The required multipliers range from 4.62x to 50.96x.",
    "4. **Top-k and expressions:** q23-q29 need actual filter/top-k fusion, shared expression projection, arithmetic kernels, and late materialization. The current stock fallback is assigned no speedup.",
    "5. **Load and storage:** the published load-time and data-size ratios are both above 2x. They need independent PAX measurements and optimization to restore Combined-score headroom.",
])
(OUT / "RESULTS.md").write_text("\n".join(lines) + "\n")
print(json.dumps(summary, indent=2))
