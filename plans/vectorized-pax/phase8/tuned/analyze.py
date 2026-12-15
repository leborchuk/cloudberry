#!/usr/bin/env python3
import csv
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parent
PHASE6 = ROOT.parent.parent / "phase6"
MINMAX_QUERIES = {"q02", "q20", "q37", "q38", "q39", "q40", "q41", "q42", "q43"}
TIED = {"q11", "q18", "q19", "q32", "q33", "q39", "q40", "q41"}


def geomean(values):
    return math.exp(sum(math.log(value) for value in values) / len(values))


def load(name):
    with (ROOT / name / "summary.csv").open() as source:
        timings = {
            (row["query"], row["planner"], row["mode"]): float(row["hot_ms"])
            for row in csv.DictReader(source)
        }
    results = json.loads((ROOT / name / "results.json").read_text())
    assert len(results) == 172 and all(result["success"] for result in results)
    assert all(result["exact_match"] for result in results if result["query"] not in TIED)
    deterministic = json.loads((ROOT / name / "deterministic-results.json").read_text())
    assert len(deterministic) == 16 and all(row["exact_match"] for row in deterministic)
    assert {row["query"] for row in deterministic} == TIED
    with (ROOT / name / "timings.csv").open() as source:
        assert sum(1 for _ in csv.DictReader(source)) == 516
    plans = {}
    for section in (ROOT / name / "plans.txt").read_text().split("\nq"):
        if not section.strip():
            continue
        header, *lines = section.splitlines()
        query, planner_text, mode_text = header.split(" ")
        key = ("q" + query, planner_text.split("=")[1], mode_text.split("=")[1])
        plans[key] = "\n".join(lines)
    assert len(timings) == len(plans) == 172
    return timings, plans


direct, direct_plans = load("direct")
tuned, tuned_plans = load("grouped")
cloudberry = json.loads((PHASE6 / "projection" / "published-cloudberry.json").read_text())
clickhouse = json.loads((PHASE6 / "projection" / "published-clickhouse.json").read_text())


def hot(result):
    return min(result[1:])


def best(query, values, mode):
    candidates = []
    for planner in ("off", "on"):
        key = (query, planner, mode)
        candidates.append((values[key], planner))
    return min(candidates)


def active(query, planner):
    if query in MINMAX_QUERIES:
        return True
    plan = tuned_plans[(query, planner, "on")]
    has_index = "Index Only Scan" in plan
    has_vector = any(operator in plan
                     for operator in ("VecAgg(", "VecHashAgg(", "VecTopK", "VecFilter"))
    return has_index or (has_vector and tuned[(query, planner, "on")] <=
                         0.9 * tuned[(query, planner, "off")])


def active_label(query, planner):
    labels = []
    plan = tuned_plans[(query, planner, "on")]
    if "VecAgg(" in plan:
        labels.append("VecAgg")
    if "VecHashAgg(" in plan:
        labels.append("VecHashAgg")
    if "VecTopK" in plan:
        labels.append("VecTopK")
    if "Index Only Scan" in plan:
        labels.append("IndexOnly")
    if not labels and "VecFilter" in plan:
        labels.append("VecFilter")
    if query in MINMAX_QUERIES:
        labels.append("minmax")
    return "+".join(labels) if labels else "stock"


rows = []
for index in range(1, 44):
    query = f"q{index:02d}"
    direct_ms, direct_planner = best(query, direct, "off")
    local_ms, local_planner = best(query, tuned, "on")
    candidates = [(tuned[(query, planner, "on")], planner)
                  for planner in ("off", "on") if active(query, planner)]
    if candidates:
        active_ms, active_planner = min(candidates)
        speedup = direct_ms / active_ms
        label = active_label(query, active_planner)
        planner = f"{'Postgres' if active_planner == 'off' else 'ORCA'}/{label}"
    else:
        speedup = 1.0
        planner = "stock"
        if any("VecHashAgg(" in tuned_plans[(query, candidate, "on")]
               for candidate in ("off", "on")):
            planner = "VecHashAgg parity"
    cb = hot(cloudberry["result"][index - 1])
    ch = hot(clickhouse["result"][index - 1])
    projected = cb / speedup
    target = 2.0 * ch
    rows.append({
        "query": query,
        "direct_stock_ms": direct_ms,
        "direct_planner": "Postgres" if direct_planner == "off" else "ORCA",
        "local_tuned_ms": local_ms,
        "local_planner": "Postgres" if local_planner == "off" else "ORCA",
        "active_path": planner,
        "combined_speedup": speedup,
        "cloudberry_hot_s": cb,
        "clickhouse_hot_s": ch,
        "projected_current_s": projected,
        "needed_for_2x_s": target,
        "additional_speedup_needed": max(1.0, projected / target),
        "official_cloudberry_speedup_needed": max(1.0, cb / target),
        "remaining_time_s": max(0.0, projected - target),
        "meets_2x": projected <= target,
    })

report_rows = sorted(rows, key=lambda row: (-row["additional_speedup_needed"], row["query"]))
fields = list(rows[0])
with (ROOT / "per-query.csv").open("w", newline="") as target:
    writer = csv.DictWriter(target, fieldnames=fields)
    writer.writeheader()
    writer.writerows(report_rows)

load_ratio = cloudberry["load_time"] / clickhouse["load_time"]
size_ratio = cloudberry["data_size"] / clickhouse["data_size"]
baseline_hot = geomean([(0.01 + hot(cb)) / (0.01 + hot(ch))
                        for cb, ch in zip(cloudberry["result"], clickhouse["result"])])
baseline_cold = geomean([(0.01 + cb[0]) / (0.01 + hot(ch))
                         for cb, ch in zip(cloudberry["result"], clickhouse["result"])])
projected_hot = geomean([(0.01 + row["projected_current_s"]) / (0.01 + row["clickhouse_hot_s"])
                         for row in rows])
projected_cold = geomean([
    (0.01 + cloudberry["result"][index][0] / row["combined_speedup"]) /
    (0.01 + row["clickhouse_hot_s"]) for index, row in enumerate(rows)
])


def combined(hot_score, cold_score):
    return hot_score ** 0.6 * cold_score ** 0.2 * load_ratio ** 0.1 * size_ratio ** 0.1


summary = {
    "queries_meeting_2x": sum(row["meets_2x"] for row in rows),
    "baseline_hot_ratio": baseline_hot,
    "projected_hot_ratio": projected_hot,
    "baseline_combined_ratio": combined(baseline_hot, baseline_cold),
    "projected_combined_ratio": combined(projected_hot, projected_cold),
    "load_time_ratio": load_ratio,
    "data_size_ratio": size_ratio,
}
(ROOT / "summary.json").write_text(json.dumps(summary, indent=2))

lines = [
    "# Current tuned ClickBench results and the 2x ClickHouse target",
    "",
    "The current implementation uses the native vector executor with exact, memory-bounded distinct and grouped partial aggregation, overflow-checked vector arithmetic, zero-copy string filtering and UTF-8 length evaluation, focused PAX min/max statistics, Odyssey session pooling, and `work_mem=1GB` per operation per segment. Bloom filters and Velox are excluded. All 43 queries ran with both planners and vectorization off/on, with 516 timing samples per suite. Hot time is the minimum of runs two and three.",
    "",
    "The local tuned time is the best current configuration per query on one million rows. The projection divides published full-dataset Cloudberry time by the measured direct-stock/tuned speedup only for queries with an active vector operator and at least a 10% paired same-run gain, or a proven min/max predicate. Vector parity and stock shapes receive no estimated speedup, and Odyssey receives no separate estimated speedup. The needed time is `2 * published ClickHouse hot time` on c8g.metal-48xl. `Additional speedup` starts from the tuned projection, while the final speedup column starts from the original published Cloudberry result. This is a scenario, not a full-scale score.",
    "",
    "Published sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json) and [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json).",
    "",
    "The table is sorted by the additional speedup still required, largest first. Measured improvement is the direct-stock/local-vector speedup used by the projection; parity paths receive 1.00x.",
    "",
    "| Query | Implemented path | Direct stock (ms) | Local tuned (ms) | Measured improvement | Projected current (s) | Needed for 2x CH (s) | Additional speedup | Official CB speedup needed |",
    "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
]
for row in report_rows:
    lines.append(
        f"| {row['query']} | {row['active_path']} | {row['direct_stock_ms']:.3f} | "
        f"{row['local_tuned_ms']:.3f} | {row['combined_speedup']:.2f}x | "
        f"{row['projected_current_s']:.3f} | {row['needed_for_2x_s']:.3f} | "
        f"{row['additional_speedup_needed']:.2f}x | {row['official_cloudberry_speedup_needed']:.2f}x |"
    )

lines.extend([
    "",
    "## Implemented optimizations",
    "",
    "- **Ungrouped vector aggregation:** count, sum, average, min/max, filters, and computed inputs emit stock partial states.",
    "- **Exact distinct aggregation:** memory-bounded hash deduplication with sorted-run spilling and merge; q05 is the main ClickBench example.",
    "- **Grouped and simple aggregation:** existing partial HashAgg nodes are replaced by VecHashAgg with recursive spilling and streamed final-group output. Non-distinct simple count, sum, and average emit stock final states through catalog finalizers. Selective VecFilter also accelerates stock aggregates without adding stages. Q08, q13, q16, q28, q31, q32, and q36 show measured wins.",
    "- **Universal scans and additional aggregate shapes:** supported direct scans use VecScan without profitability gates. Single-stage and streaming partial HashAgg use the same replacement, mixed grouped distinct retains deduplication keys, and `extract(minute ...)` works as a numeric grouping key. Q10, q17, q18, and q19 show measured gains; q33 and q40 use vector scan/filter below their existing Motion and stock final aggregate.",
    "- **String filtering, length, and text aggregates:** zero-copy Arrow string views accelerate comparisons and substring LIKE; allocation-free UTF-8 length uses an ASCII fast path and direct aggregate updates. Text min/max preserves collation semantics. Q24 uses fused VecTopK, while q21-q23 use VecAgg/VecHashAgg or selective VecFilter beneath stock aggregates.",
    "- **Overflow-checked arithmetic:** integer column/constant addition, subtraction, and multiplication are fused into VecAgg; q30 is the main example.",
    "- **PAX min/max statistics and sparse filters:** selective queries avoid reading groups when the predicate cannot match.",
    "- **PAX index-only scans:** ordered covering and partial B-tree indexes replace SeqScan and TopK for q25-q27. Snapshot-aware visibility checks avoid decoding table rows; measured execution reports zero heap fetches.",
    "- **Test runtime:** Odyssey session pooling and `work_mem=1GB` are used consistently. Odyssey receives no separate projected speedup.",
    "",
    "## Aggregate results",
    "",
    "| Planner | Vector | Direct stock total (ms) | Tuned total (ms) | Tuned/direct |",
    "| --- | --- | ---: | ---: | ---: |",
])
for planner in ("off", "on"):
    for mode in ("off", "on"):
        direct_total = sum(direct[(f"q{index:02d}", planner, mode)] for index in range(1, 44))
        tuned_total = sum(tuned[(f"q{index:02d}", planner, mode)] for index in range(1, 44))
        lines.append(f"| {'Postgres' if planner == 'off' else 'ORCA'} | {mode} | {direct_total:.3f} | {tuned_total:.3f} | {tuned_total / direct_total:.3f}x |")
lines.extend([
    "",
    f"- Queries projected within 2x ClickHouse: **{summary['queries_meeting_2x']}/43**.",
    f"- Hot geometric-mean ratio: **{baseline_hot:.2f}x -> {projected_hot:.2f}x**.",
    f"- Combined ratio: **{summary['baseline_combined_ratio']:.2f}x -> {summary['projected_combined_ratio']:.2f}x**.",
    f"- Load-time ratio remains **{load_ratio:.2f}x** and data-size ratio **{size_ratio:.2f}x**; full-scale PAX load and size were not remeasured.",
    "- Direct and tuned suites each produced 172 successful outputs and 516 timing samples. Every non-tied stock/vector output matches exactly, and all 16 deterministic tie-breaker checks pass per suite.",
    "",
    "## Closest remaining queries",
    "",
    "These queries need the smallest additional multipliers to reach 2x ClickHouse:",
    "",
])
for row in sorted((row for row in rows if not row["meets_2x"]),
                  key=lambda row: row["additional_speedup_needed"])[:10]:
    lines.append(f"- {row['query']}: **{row['additional_speedup_needed']:.2f}x** additional speedup; projected {row['projected_current_s']:.3f}s versus needed {row['needed_for_2x_s']:.3f}s.")
lines.extend([
    "",
    "`per-query.csv` also contains direct-stock time, published Cloudberry/ClickHouse times, combined measured speedup, remaining seconds, and the active planner/path. `direct/` and `grouped/` contain raw timings, plans, outputs, and correctness checks. Focused five-run benchmarks are in `GROUPED-BENCHMARK.md`, `STRING-BENCHMARK.md`, `TEXT-AGGREGATE-BENCHMARK.md`, and `SIMPLE-COUNT-BENCHMARK.md`.",
])
(ROOT / "RESULTS.md").write_text("\n".join(lines) + "\n")
print(json.dumps(summary, indent=2))
