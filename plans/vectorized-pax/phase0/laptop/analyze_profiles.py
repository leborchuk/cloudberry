#!/usr/bin/env python3
import csv
import json
from pathlib import Path
import re
import statistics

OUT = Path(__file__).resolve().parent
CATEGORIES = (
    "decompression",
    "column_decode_read",
    "metadata_open",
    "storage_row_glue",
    "executor_agg",
    "other",
)


def category(stack):
    lower = stack.lower()
    if "zstd" in lower:
        return "decompression"
    if any(token in stack for token in (
        "BuildEncodingColumn", "PaxEncodingColumn", "DatumStreamBlockRead_",
        "datumstreamread_advance", "datumstreamread_block", "datumstreamread_get",
    )):
        return "column_decode_read"
    if any(token in stack for token in (
        "OrcReader::ReadGroup", "OrcFormatReader::ReadStripe", "TableReader::Open",
        "OrcFormatReader::Open", "MicroPartition",
    )):
        return "metadata_open"
    if any(token in stack for token in (
        "pax::", "aoco_getnextslot", "aocs_getnext", "AppendOnlyVisimap",
        "AOTupleId", "AppendOnlyStorageRead",
    )):
        return "storage_row_glue"
    if any(token in stack for token in (
        "advance_aggregates", "ExecAgg", "int8inc", "ExecInterpExpr", "ExecScan",
        "SeqNext", "fetch_input_tuple", "ExecProcNode", "agg_retrieve_direct",
    )):
        return "executor_agg"
    return "other"


def main():
    summaries = []
    leaves = []
    captures = []
    for path in sorted(OUT.glob("*-planner-off.folded")):
        capture = path.name.removesuffix("-planner-off.folded")
        totals = {name: 0 for name in CATEGORIES}
        leaf_totals = {}
        for line in path.read_text().splitlines():
            stack, value = line.rsplit(" ", 1)
            count = int(value)
            totals[category(stack)] += count
            leaf = stack.rsplit(";", 1)[-1]
            leaf_totals[leaf] = leaf_totals.get(leaf, 0) + count
        total = sum(totals.values())
        for name in CATEGORIES:
            summaries.append({
                "capture": capture,
                "category": name,
                "cycles": totals[name],
                "percent": f"{100 * totals[name] / total:.3f}",
            })
        for leaf, count in sorted(leaf_totals.items(), key=lambda item: item[1], reverse=True):
            leaves.append({
                "capture": capture,
                "leaf": leaf,
                "cycles": count,
                "percent": f"{100 * count / total:.3f}",
            })

        prefix = OUT / f"{capture}-planner-off"
        session = json.loads(Path(f"{prefix}.session.json").read_text())
        repeats = session["repeats_per_capture"]
        query_text = Path(f"{prefix}.query.log").read_text()
        times = [float(value) for value in re.findall(r"^Time: ([\d.]+) ms", query_text, re.M)]
        if len(times) != 2 * repeats + 2:
            raise ValueError(f"Unexpected timing count for {capture}: {len(times)}")
        record_times = times[repeats + 1:2 * repeats + 1]
        counters = {}
        for row in csv.reader(Path(f"{prefix}.perf-stat.csv").read_text().splitlines()):
            name = row[2]
            if name.startswith("cpu_atom/") or name.startswith("cpu_core/"):
                kind = "atom" if name.startswith("cpu_atom/") else "core"
                event = name.split("/", 2)[1]
                name = f"{kind}_{event}"
            counters[name] = counters.get(name, 0) + float(row[0])
        perf_text = Path(f"{prefix}.perf.txt").read_text()
        captures.append({
            "capture": capture,
            "stat_task_clock_ms": counters["task-clock"],
            "stat_query_median_ms": statistics.median(times[:repeats]),
            "record_query_median_ms": statistics.median(record_times),
            "record_query_min_ms": min(record_times),
            "record_query_max_ms": max(record_times),
            "stat_core_cycles": int(counters["core_cycles"]),
            "stat_atom_cycles": int(counters["atom_cycles"]),
            "stat_core_instructions": int(counters["core_instructions"]),
            "stat_atom_instructions": int(counters["atom_instructions"]),
            "stat_core_cache_misses": int(counters["core_cache-misses"]),
            "stat_atom_cache_misses": int(counters["atom_cache-misses"]),
            "counters_scaled": 1,
            "record_core_samples": perf_text.count(" cpu_core/cycles/u:"),
            "record_atom_samples": perf_text.count(" cpu_atom/cycles/u:"),
        })
    with (OUT / "profile-summary.csv").open("w", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=("capture", "category", "cycles", "percent"))
        writer.writeheader()
        writer.writerows(summaries)
    with (OUT / "profile-leaves.csv").open("w", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=("capture", "leaf", "cycles", "percent"))
        writer.writeheader()
        writer.writerows(leaves)
    with (OUT / "capture-summary.csv").open("w", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=tuple(captures[0]))
        writer.writeheader()
        writer.writerows(captures)


if __name__ == "__main__":
    main()
