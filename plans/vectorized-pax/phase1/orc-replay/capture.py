#!/usr/bin/env python3
import argparse
import datetime
import json
import os
from pathlib import Path
import shlex
import signal
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
CASES = {
    "hits-narrow": ("hits-content0-block0.porc", 105, 9, "false", 0),
    "hits-wide": ("hits-content0-block0.porc", 105, 9, "true", 0),
    "mixed-wide": ("mixed-content1-block0.porc", 3, 1, "true", 0),
    "mixed-deletes": ("mixed-content1-block0.porc", 3, 1, "true", 1),
}


def wait_for(path, process):
    deadline = time.monotonic() + 120
    while not path.exists():
        if process.poll() is not None:
            raise RuntimeError(f"psql exited with {process.returncode}")
        if time.monotonic() > deadline:
            raise TimeoutError(f"timed out waiting for {path}")
        time.sleep(0.05)


def stop_perf(process):
    if process.poll() is None:
        process.send_signal(signal.SIGINT)
    return process.wait(timeout=60)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("case", choices=CASES)
    parser.add_argument("--repeats", type=int, default=10000)
    parser.add_argument("--output")
    args = parser.parse_args()

    pg_config = os.environ.get("PG_CONFIG", "pg_config")
    includes = subprocess.check_output([pg_config, "--includedir"], text=True).strip()
    server = subprocess.check_output([pg_config, "--includedir-server"], text=True).strip()
    lib = subprocess.check_output([pg_config, "--pkglibdir"], text=True).strip()
    bindir = subprocess.check_output([pg_config, "--bindir"], text=True).strip()
    pax_source = os.environ.get(
        "PAX_SOURCE", str(HERE.parents[3] / "contrib/pax_storage/src/cpp")
    )
    prefix = Path(args.output) if args.output else HERE / "perf" / f"{args.case}-final"
    prefix.parent.mkdir(parents=True, exist_ok=True)
    fixture, natts, user_index, wide, deletes = CASES[args.case]

    preflight = subprocess.run(
        ["perf", "record", "-e", "cycles:u", "-o", "/dev/null", "--", "true"],
        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
    )
    event = "cycles:u" if preflight.returncode == 0 else "cpu-clock:u"
    prefix.with_suffix(".perf-preflight.txt").write_text(preflight.stderr)
    if preflight.returncode != 0:
        software = subprocess.run(
            ["perf", "record", "-e", event, "-o", "/dev/null", "--", "true"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
        )
        prefix.with_suffix(".perf-preflight.txt").write_text(
            preflight.stderr + software.stderr
        )
        if software.returncode != 0:
            raise RuntimeError("perf cannot open hardware or software events")

    with tempfile.TemporaryDirectory(prefix="orc-replay-capture-") as temporary:
        control = Path(temporary)
        module = control / "orc_replay.so"
        ready = control / "ready"
        start = control / "record-start"
        done = control / "record-done"
        pid_path = control / "backend-pid"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-g", "-fPIC",
            "-shared", f"-I{server}", f"-I{includes}", f"-I{includes}/pax",
            f"-I{pax_source}", str(HERE / "replay.cc"), f"-L{lib}",
            f"-Wl,-rpath,{lib}", "-l:pax.so", "-o", str(module),
        ], check=True)
        call = (
            f"SELECT pg_temp.orc_replay('{HERE / fixture}', {natts}, {user_index}, "
            f"{wide}, {deletes}, {{repeats}});"
        )
        sql = f"""CREATE FUNCTION pg_temp.orc_replay(text, int, int, bool, int, int)
RETURNS text AS '{module}', 'orc_replay' LANGUAGE C STRICT;
{call.format(repeats=0)}
\\copy (SELECT pg_backend_pid()) TO {shlex.quote(str(pid_path))}
\\! touch {shlex.quote(str(ready))}
\\! while [ ! -f {shlex.quote(str(start))} ]; do sleep 0.05; done
{call.format(repeats=args.repeats)}
\\! touch {shlex.quote(str(done))}
"""
        perf_record = None
        with prefix.with_suffix(".query.log").open("w") as query_log:
            psql = subprocess.Popen(
                [f"{bindir}/psql", "-XAt", "-v", "ON_ERROR_STOP=1"],
                stdin=subprocess.PIPE, stdout=query_log, stderr=subprocess.STDOUT,
                text=True, bufsize=1,
            )
            try:
                psql.stdin.write(sql)
                psql.stdin.flush()
                wait_for(ready, psql)
                backend_pid = int(pid_path.read_text().strip())
                metadata = {
                    "timestamp": datetime.datetime.now().astimezone().isoformat(),
                    "case": args.case,
                    "repeats": args.repeats,
                    "backend_pid": backend_pid,
                    "record_event": event,
                    "record_frequency_hz": 199,
                    "call_graph": "dwarf,8192",
                    "git_revision": subprocess.check_output(
                        ["git", "rev-parse", "HEAD"], text=True
                    ).strip(),
                }
                prefix.with_suffix(".session.json").write_text(
                    json.dumps(metadata, indent=2) + "\n"
                )
                with prefix.with_suffix(".perf-record.log").open("w") as record_log:
                    perf_record = subprocess.Popen([
                        "perf", "record", "-e", event, "-F", "199",
                        "--call-graph", "dwarf,8192", "-p", str(backend_pid),
                        "-o", str(prefix.with_suffix(".perf.data")),
                    ], stdout=subprocess.DEVNULL, stderr=record_log)
                    time.sleep(0.2)
                    if perf_record.poll() is not None:
                        raise RuntimeError(
                            f"perf record exited with {perf_record.returncode}"
                        )
                    start.touch()
                    wait_for(done, psql)
                    stop_perf(perf_record)
                psql.stdin.close()
                if psql.wait(timeout=60) != 0:
                    raise RuntimeError("psql failed")
            finally:
                start.touch()
                if perf_record is not None and perf_record.poll() is None:
                    stop_perf(perf_record)
                if psql.poll() is None:
                    psql.terminate()
                    psql.wait(timeout=60)

    with prefix.with_suffix(".perf.txt").open("w") as output:
        subprocess.run([
            "perf", "script", "-i", str(prefix.with_suffix(".perf.data"))
        ], stdout=output, check=True)
    with prefix.with_suffix(".perf-report.txt").open("w") as output:
        subprocess.run([
            "perf", "report", "-i", str(prefix.with_suffix(".perf.data")),
            "--stdio", "--no-children",
        ], stdout=output, check=True)
    with prefix.with_suffix(".perf.txt").open() as source, \
            prefix.with_suffix(".folded").open("w") as output:
        subprocess.run([
            "perl", "/tmp/cb-phase0/input/stackcollapse-perf.pl"
        ], stdin=source, stdout=output, check=True)
    with prefix.with_suffix(".folded").open() as source, \
            prefix.with_suffix(".svg").open("w") as output:
        subprocess.run([
            "perl", "/tmp/cb-phase0/input/flamegraph.pl", "--title",
            f"PAX ORC replay {args.case}, final row reader",
        ], stdin=source, stdout=output, check=True)
    print(prefix)


if __name__ == "__main__":
    main()
