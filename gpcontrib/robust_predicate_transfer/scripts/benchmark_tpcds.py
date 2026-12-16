#!/usr/bin/env python3
# Licensed to the Apache Software Foundation (ASF) under one
# or more contributor license agreements. See the NOTICE file
# distributed with this work for additional information
# regarding copyright ownership. The ASF licenses this file
# to you under the Apache License, Version 2.0 (the
# "License"); you may not use this file except in compliance
# with the License. You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing,
# software distributed under the License is distributed on an
# "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
# KIND, either express or implied. See the License for the
# specific language governing permissions and limitations
# under the License.

"""Compare exact results and execution times of TPC-DS filters off/Anser/RPT."""

import argparse
import csv
import hashlib
import json
import math
import re
import statistics
import subprocess
import time
from pathlib import Path


def split_sql(sql):
    result = []
    start = 0
    i = 0
    quote = line = block = False
    while i < len(sql):
        c = sql[i]
        n = sql[i:i + 2]
        if line:
            if c == '\n':
                line = False
        elif block:
            if n == '*/':
                block = False
                i += 1
        elif quote:
            if c == "'":
                if i + 1 < len(sql) and sql[i + 1] == "'":
                    i += 1
                else:
                    quote = False
        elif n == '--':
            line = True
            i += 1
        elif n == '/*':
            block = True
            i += 1
        elif c == "'":
            quote = True
        elif c == ';':
            part = sql[start:i].strip()
            start = i + 1
            if re.sub(r'--[^\n]*', '', part).strip():
                result.append(part)
        i += 1
    part = sql[start:].strip()
    if re.sub(r'--[^\n]*', '', part).strip():
        result.append(part)
    return result


def execution_times(plan):
    matches = re.findall(r'Execution Time: ([\d.]+) ms', plan)
    if not matches:
        matches = re.findall(r'Total runtime: ([\d.]+) ms', plan)
    if not matches:
        raise RuntimeError('server execution time missing')
    planning = re.findall(r'Planning Time: ([\d.]+) ms', plan)
    return float(matches[-1]), float(planning[-1]) if planning else 0.0


def summarize(records, query_ids, optimizers, samples):
    summary = {
        'queries': len(query_ids),
        'samples': samples,
        'optimizers': {},
        'method': 'Interleaved EXPLAIN ANALYZE TIMING OFF samples after one exact-result warmup per arm.',
    }
    for optimizer in optimizers:
        opt_records = [r for r in records if r['optimizer'] == optimizer]
        measured = [r for r in opt_records
                    if r['phase'] == 'measured' and r['status'] == 'ok']
        warm = [r for r in opt_records if r['phase'] == 'warmup']
        result = {
            'failures': [
                {'query_id': r['query_id'], 'arm': r['arm'],
                 'status': r['status'], 'error': r['error']}
                for r in opt_records if r['status'] != 'ok'
            ],
            'result_mismatches': [],
        }
        for qid in query_ids:
            base = [r for r in warm if r['query_id'] == qid and r['arm'] == 'off']
            for arm in ['anser', 'rpt']:
                other = [r for r in warm if r['query_id'] == qid and r['arm'] == arm]
                if base and other and base[0]['digest'] != other[0]['digest']:
                    result['result_mismatches'].append({'query_id': qid, 'arm': arm})
        for metric in ['execution_ms', 'planning_ms', 'client_ms']:
            result[metric] = {}
            for arm in ['off', 'anser', 'rpt']:
                result[metric][arm] = sum(statistics.median(
                    [r[metric] for r in measured if r['query_id'] == qid and r['arm'] == arm])
                    for qid in query_ids
                    if any(r['query_id'] == qid and r['arm'] == arm for r in measured))
        for baseline, candidate in [('off', 'anser'), ('off', 'rpt'), ('anser', 'rpt')]:
            ratios = []
            changes = []
            for qid in query_ids:
                base_values = [r['execution_ms'] for r in measured
                               if r['query_id'] == qid and r['arm'] == baseline]
                candidate_values = [r['execution_ms'] for r in measured
                                    if r['query_id'] == qid and r['arm'] == candidate]
                if not base_values or not candidate_values:
                    continue
                base = statistics.median(base_values)
                value = statistics.median(candidate_values)
                ratios.append(value / base)
                changes.append({'query_id': qid, 'baseline_ms': base,
                                'candidate_ms': value, 'ratio': value / base,
                                'delta_ms': value - base})
            result[f'{candidate}_vs_{baseline}'] = {
                'geomean_ratio': (math.exp(sum(math.log(r) for r in ratios) / len(ratios))
                                  if ratios else None),
                'faster_over_5pct': [c['query_id'] for c in changes if c['ratio'] < 0.95],
                'slower_over_5pct': [c['query_id'] for c in changes if c['ratio'] > 1.05],
                'changes': sorted(changes, key=lambda c: c['ratio'], reverse=True),
            }
        summary['optimizers'][optimizer] = result
    return summary


class Benchmark:
    def __init__(self, args):
        self.args = args
        self.out = args.output
        self.out.mkdir(parents=True, exist_ok=True)
        (self.out / 'plans').mkdir(exist_ok=True)
        (self.out / 'results').mkdir(exist_ok=True)
        self.raw = (self.out / 'raw-samples.jsonl').open('w', buffering=1)
        self.csv_raw = (self.out / 'raw-samples.csv').open('w', buffering=1)
        fields = ['optimizer', 'query_id', 'arm', 'phase', 'round', 'status',
                  'client_ms', 'planning_ms', 'execution_ms', 'rows',
                  'digest', 'error', 'parts']
        self.writer = csv.DictWriter(self.csv_raw, fieldnames=fields)
        self.writer.writeheader()

    def close(self):
        self.raw.close()
        self.csv_raw.close()

    def psql(self, sql):
        args = self.args
        command = [args.psql, '-XqAt', '-v', 'ON_ERROR_STOP=1', '-d', args.database]
        if args.host:
            command += ['-h', args.host]
        if args.port:
            command += ['-p', str(args.port)]
        if args.user:
            command += ['-U', args.user]
        return subprocess.run(command, input=sql, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, universal_newlines=True)

    def settings(self, optimizer, arm):
        return ';\n'.join([
            "SET application_name='rpt_tpcds_benchmark'",
            'SET search_path=tpcds,public',
            'SET log_min_messages=warning',
            f'SET optimizer={optimizer}',
            'SET anser.runtime_filter=' + ('on' if arm == 'anser' else 'off'),
            'SET rpt.enable=' + ('on' if arm == 'rpt' else 'off'),
            'SET anser.debug=off',
            'SET rpt.debug=off',
            f"SET statement_timeout='{self.args.statement_timeout}'",
            f"SET anser.timeout_ms={self.args.anser_timeout_ms}",
            f"SET statement_mem='{self.args.statement_mem}'",
            f"SET work_mem='{self.args.work_mem}'",
        ]) + ';\n'

    def run(self, optimizer, qid, sql, arm, phase, repeat):
        record = dict(optimizer=optimizer, query_id=qid, arm=arm, phase=phase,
                      round=repeat, status='ok', client_ms=None, planning_ms=None,
                      execution_ms=None, rows=0, digest=None, error=None, parts=0)
        started = time.perf_counter()
        plans = []
        results = []
        total_exec = 0.0
        total_plan = 0.0
        try:
            for statement in split_sql(sql):
                record['parts'] += 1
                if phase == 'warmup':
                    response = self.psql(self.settings(optimizer, arm) +
                                         f'COPY (\n{statement}\n) TO STDOUT;\n')
                else:
                    response = self.psql(self.settings(optimizer, arm) +
                                         'EXPLAIN (ANALYZE, TIMING OFF, SUMMARY ON, COSTS OFF) ' +
                                         statement + ';\n')
                if response.returncode != 0:
                    raise RuntimeError(response.stderr.strip() or response.stdout.strip())
                if phase == 'warmup':
                    rows = response.stdout.split('\n')[:-1]
                    record['rows'] += len(rows)
                    results.append(sorted(rows))
                else:
                    plans.append(response.stdout)
                    execution, planning = execution_times(response.stdout)
                    total_exec += execution
                    total_plan += planning
            if phase == 'warmup':
                payload = json.dumps(results, ensure_ascii=False)
                name = f'{optimizer}-q{qid:02d}-{arm}.json'
                (self.out / 'results' / name).write_text(payload)
                record['digest'] = hashlib.sha256(payload.encode()).hexdigest()
            else:
                record['execution_ms'] = total_exec
                record['planning_ms'] = total_plan
        except Exception as error:
            record['status'] = 'timeout' if 'timeout' in str(error).lower() else 'error'
            record['error'] = str(error)
        finally:
            record['client_ms'] = 1000 * (time.perf_counter() - started)
            if phase != 'warmup' and (repeat == 1 or record['status'] != 'ok'):
                name = f'{optimizer}-q{qid:02d}-{arm}-{repeat}.txt'
                (self.out / 'plans' / name).write_text('\n\n'.join(plans))
            self.raw.write(json.dumps(record, default=str) + '\n')
            self.writer.writerow(record)
        return record

    def save_settings(self):
        response = self.psql("SELECT name,setting,unit FROM pg_settings "
                             "WHERE name LIKE 'rpt.%' OR name LIKE 'anser.%' "
                             "OR name IN ('statement_mem','work_mem','statement_timeout') "
                             'ORDER BY name')
        if response.returncode != 0:
            raise RuntimeError(response.stderr.strip())
        (self.out / 'settings.json').write_text(response.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--database', required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--psql', default='psql')
    parser.add_argument('--host')
    parser.add_argument('--port', type=int)
    parser.add_argument('--user')
    parser.add_argument('--optimizer', choices=('off', 'on', 'both'), default='both')
    parser.add_argument('--queries', type=int, nargs='+')
    parser.add_argument('--samples', type=int, default=3)
    parser.add_argument('--statement-timeout', default='120s')
    parser.add_argument('--statement-mem', default='128MB')
    parser.add_argument('--work-mem', default='64MB')
    parser.add_argument('--anser-timeout-ms', type=int, default=60000)
    args = parser.parse_args()
    if args.samples < 1:
        parser.error('--samples must be positive')
    if args.queries and any(q < 1 or q > 99 for q in args.queries):
        parser.error('--queries values must be between 1 and 99')

    benchmark = Benchmark(args)
    try:
        response = benchmark.psql("SELECT coalesce(json_agg(json_build_object("
                                  "'query_id',query_id,'query_text',query_text) "
                                  "ORDER BY query_id),'[]') FROM tpcds.query")
        if response.returncode != 0:
            raise RuntimeError(response.stderr.strip())
        queries = json.loads(response.stdout)
        if args.queries:
            wanted = set(args.queries)
            queries = [q for q in queries if q['query_id'] in wanted]
        if not queries:
            raise RuntimeError('no matching queries in tpcds.query; run tpcds.gen_query() first')
        benchmark.save_settings()
        optimizers = ['off', 'on'] if args.optimizer == 'both' else [args.optimizer]
        query_ids = [q['query_id'] for q in queries]
        for optimizer in optimizers:
            for query in queries:
                qid = query['query_id']
                sql = query['query_text']
                arms = ['off', 'anser', 'rpt']
                arms = arms[qid % 3:] + arms[:qid % 3]
                warm = {arm: benchmark.run(optimizer, qid, sql, arm, 'warmup', 0)
                        for arm in arms}
                for repeat in range(1, args.samples + 1):
                    order = arms[repeat - 1:] + arms[:repeat - 1]
                    for arm in order:
                        benchmark.run(optimizer, qid, sql, arm, 'measured', repeat)
                status = {arm: ('MATCH' if warm[arm]['digest'] == warm['off']['digest']
                                else 'CHECK') for arm in arms}
                failures = [arm for arm in arms if warm[arm]['status'] != 'ok']
                print(f'{optimizer} q{qid:02d} {status} errors={failures}', flush=True)
        benchmark.close()
        records = [json.loads(line) for line in
                   (args.output / 'raw-samples.jsonl').read_text().splitlines()]
        summary = summarize(records, query_ids, optimizers, args.samples)
        (args.output / 'summary.json').write_text(json.dumps(summary, indent=2))
        for optimizer in optimizers:
            result = summary['optimizers'][optimizer]
            print(optimizer, 'execution_ms', result['execution_ms'],
                  'failures', len(result['failures']),
                  'mismatches', len(result['result_mismatches']))
        return int(any(summary['optimizers'][o]['failures'] or
                       summary['optimizers'][o]['result_mismatches'] for o in optimizers))
    except Exception:
        benchmark.close()
        raise


if __name__ == '__main__':
    raise SystemExit(main())
