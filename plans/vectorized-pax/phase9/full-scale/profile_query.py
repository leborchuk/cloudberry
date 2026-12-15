#!/usr/bin/env python3
import argparse
import datetime
import json
import os
from pathlib import Path
import re
import shlex
import signal
import subprocess
import tempfile
import time

OUT = Path(__file__).resolve().parent
QUERIES = [query.strip() for query in
           (OUT.parent.parent / "phase6/clickbench/queries.sql").read_text().split(";\n")
           if query.strip()]
HARDWARE_EVENTS = "task-clock,cycles,instructions,branches,branch-misses,cache-references,cache-misses,context-switches,cpu-migrations,page-faults"
SOFTWARE_EVENTS = "task-clock,context-switches,cpu-migrations,page-faults"


def wait_for(path, process, timeout=3600):
    deadline = time.monotonic() + timeout
    while not path.exists():
        if process.poll() is not None:
            raise RuntimeError(f"psql exited with {process.returncode} before creating {path}")
        if time.monotonic() > deadline:
            raise TimeoutError(f"Timed out waiting for {path}")
        time.sleep(0.05)


def stop_perf(process):
    if process.poll() is None:
        process.send_signal(signal.SIGINT)
    return process.wait(timeout=60)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("query", choices=[f"q{index:02d}" for index in range(1, 44)])
    parser.add_argument("--table", default="hits_pax")
    parser.add_argument("--planner", choices=("off", "on"), default="off")
    parser.add_argument("--mode", choices=("off", "on"), default="on")
    parser.add_argument("--repeats", type=int, default=1)
    parser.add_argument("--event", default="cycles:u")
    parser.add_argument("--frequency", type=int, default=199)
    parser.add_argument("--work-mem-kb", type=int, default=1048576)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.repeats < 1 or args.frequency < 1:
        parser.error("--repeats and --frequency must be positive")
    query = QUERIES[int(args.query[1:]) - 1].replace("hits_pax", args.table)
    prefix = args.output.resolve()
    prefix.parent.mkdir(parents=True, exist_ok=True)
    query_log_path = prefix.with_suffix(".query.log")
    record_log_path = prefix.with_suffix(".perf-record.log")
    stat_path = prefix.with_suffix(".perf-stat.csv")
    session_path = prefix.with_suffix(".session.json")
    data_path = prefix.with_suffix(".perf.data")
    script_path = prefix.with_suffix(".perf.txt")

    preflight = subprocess.run(
        ["perf", "stat", "-e", HARDWARE_EVENTS, "--", "true"],
        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
    )
    events = HARDWARE_EVENTS if preflight.returncode == 0 else SOFTWARE_EVENTS
    record_event = args.event if preflight.returncode == 0 else "cpu-clock:u"
    preflight_text = preflight.stderr
    if preflight.returncode != 0:
        software_preflight = subprocess.run(
            ["perf", "stat", "-e", SOFTWARE_EVENTS, "--", "true"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
        )
        preflight_text += software_preflight.stderr
        if software_preflight.returncode != 0:
            prefix.with_suffix(".perf-preflight.txt").write_text(preflight_text)
            raise RuntimeError("perf cannot open hardware or software events")
    prefix.with_suffix(".perf-preflight.txt").write_text(preflight_text)

    with tempfile.TemporaryDirectory(prefix="cb-fullscale-profile-") as temporary:
        control = Path(temporary)
        ready = control / "ready"
        stat_start = control / "stat-start"
        stat_done = control / "stat-done"
        record_start = control / "record-start"
        record_done = control / "record-done"
        session_id_path = control / "session-id"
        generated = "SELECT '" + query.replace("'", "''") + \
                    f"' FROM generate_series(1, {args.repeats})"
        sql = f"""SET optimizer={args.planner};
SET vec_exec.mode={args.mode};
SET optimizer_trace_fallback=on;
SET work_mem={args.work_mem_kb};
SET timezone=UTC;
SET DateStyle='ISO,MDY';
{query};
\\copy (SELECT current_setting('gp_session_id') AS session_id) TO {shlex.quote(str(session_id_path))}
\\! touch {shlex.quote(str(ready))}
\\! while [ ! -f {shlex.quote(str(stat_start))} ]; do sleep 0.05; done
\\timing on
{generated}
\\gexec
\\timing off
\\! touch {shlex.quote(str(stat_done))}
\\! while [ ! -f {shlex.quote(str(record_start))} ]; do sleep 0.05; done
\\timing on
{generated}
\\gexec
\\timing off
\\! touch {shlex.quote(str(record_done))}
"""
        perf_stat = None
        perf_record = None
        with query_log_path.open("w") as query_log:
            psql = subprocess.Popen(
                ["psql", "-XAt", "-v", "ON_ERROR_STOP=1"],
                stdin=subprocess.PIPE, stdout=query_log, stderr=subprocess.STDOUT,
                text=True, bufsize=1,
            )
            try:
                psql.stdin.write(sql)
                psql.stdin.flush()
                wait_for(ready, psql)
                session_id = session_id_path.read_text().strip()
                processes = subprocess.check_output(
                    ["ps", "-ww", "-C", "postgres", "-o", "pid=,args="], text=True)
                candidates = [line.strip() for line in processes.splitlines()
                              if re.search(rf" con{re.escape(session_id)} +seg0( |$)", line)]
                readers = [line for line in candidates if "reader" in line]
                if len(readers) == 1:
                    candidates = readers
                if len(candidates) != 1:
                    raise RuntimeError(f"Expected one content-0 reader, found: {candidates}")
                qe_pid = int(candidates[0].split(None, 1)[0])
                metadata = {
                    "timestamp": datetime.datetime.now().astimezone().isoformat(),
                    "query": args.query,
                    "sql": query,
                    "table": args.table,
                    "planner": args.planner,
                    "vector_mode": args.mode,
                    "repeats_per_capture": args.repeats,
                    "session_id": int(session_id),
                    "qe_pid": qe_pid,
                    "qe_process": candidates[0],
                    "record_event": record_event,
                    "record_frequency_hz": args.frequency,
                    "call_graph": "dwarf,8192",
                    "stat_events": events,
                    "git_revision": subprocess.check_output(
                        ["git", "rev-parse", "HEAD"], text=True).strip(),
                }
                session_path.write_text(json.dumps(metadata, indent=2) + "\n")

                with stat_path.open("w") as stat_output:
                    perf_stat = subprocess.Popen(
                        ["perf", "stat", "-x,", "-p", str(qe_pid), "-e", events],
                        stdout=subprocess.DEVNULL, stderr=stat_output,
                    )
                    time.sleep(0.2)
                    if perf_stat.poll() is not None:
                        raise RuntimeError(f"perf stat exited with {perf_stat.returncode}")
                    stat_start.touch()
                    wait_for(stat_done, psql)
                    stop_perf(perf_stat)

                with record_log_path.open("w") as record_log:
                    perf_record = subprocess.Popen(
                        ["perf", "record", "-e", record_event, "-F", str(args.frequency),
                         "--call-graph", "dwarf,8192", "-p", str(qe_pid),
                         "-o", str(data_path)],
                        stdout=subprocess.DEVNULL, stderr=record_log,
                    )
                    time.sleep(0.2)
                    if perf_record.poll() is not None:
                        raise RuntimeError(
                            f"perf record exited with {perf_record.returncode}; see {record_log_path}")
                    record_start.touch()
                    wait_for(record_done, psql)
                    stop_perf(perf_record)
                psql.stdin.close()
                if psql.wait(timeout=60) != 0:
                    raise RuntimeError(f"psql failed; see {query_log_path}")
            finally:
                stat_start.touch()
                record_start.touch()
                if perf_stat is not None and perf_stat.poll() is None:
                    perf_stat.send_signal(signal.SIGINT)
                    perf_stat.wait(timeout=60)
                if perf_record is not None and perf_record.poll() is None:
                    perf_record.send_signal(signal.SIGINT)
                    perf_record.wait(timeout=60)
                if psql.poll() is None:
                    psql.terminate()
                    psql.wait(timeout=60)

    with script_path.open("w") as output:
        subprocess.run(["perf", "script", "-i", str(data_path)], stdout=output, check=True)
    with prefix.with_suffix(".perf-report.txt").open("w") as output:
        subprocess.run(["perf", "report", "-i", str(data_path), "--stdio", "--no-children"],
                       stdout=output, check=True)
    flamegraph = Path(os.environ.get("FLAMEGRAPH_DIR", "/tmp/cb-fullscale/FlameGraph"))
    folded_path = prefix.with_suffix(".folded")
    with script_path.open() as source, folded_path.open("w") as output:
        subprocess.run(["perl", str(flamegraph / "stackcollapse-perf.pl")],
                       stdin=source, stdout=output, check=True)
    with folded_path.open() as source, prefix.with_suffix(".svg").open("w") as output:
        subprocess.run([
            "perl", str(flamegraph / "flamegraph.pl"),
            "--title", f"Cloudberry {args.query} — content 0, planner {args.planner}, vector {args.mode}",
        ], stdin=source, stdout=output, check=True)
    print(session_path)


if __name__ == "__main__":
    main()
