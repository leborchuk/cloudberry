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

import importlib.util
from pathlib import Path
import types
import unittest


SCRIPT = Path(__file__).parents[1] / 'scripts' / 'benchmark_tpcds.py'
SPEC = importlib.util.spec_from_file_location('benchmark_tpcds', SCRIPT)
benchmark = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(benchmark)


class BenchmarkTpcdsTest(unittest.TestCase):
    def test_split_sql(self):
        sql = "SELECT ';' AS semi; -- trailing; comment\nWITH x AS (SELECT 1) SELECT * FROM x"
        self.assertEqual(len(benchmark.split_sql(sql)), 2)
        self.assertIn("';'", benchmark.split_sql(sql)[0])
        self.assertIn('WITH x AS (SELECT 1) SELECT * FROM x', benchmark.split_sql(sql)[1])

    def test_execution_times(self):
        self.assertEqual(benchmark.execution_times(
            'Planning Time: 2.5 ms\nExecution Time: 10.25 ms'), (10.25, 2.5))
        self.assertEqual(benchmark.execution_times('Total runtime: 7.5 ms'), (7.5, 0.0))
        with self.assertRaises(RuntimeError):
            benchmark.execution_times('no timing')

    def test_settings_are_complete_statements(self):
        bench = benchmark.Benchmark.__new__(benchmark.Benchmark)
        bench.args = types.SimpleNamespace(statement_timeout='120s',
            anser_timeout_ms=60000, statement_mem='128MB', work_mem='64MB')
        sql = bench.settings('on', 'rpt')
        self.assertEqual(sql.count(';'), 12)
        self.assertIn('SET optimizer=on;', sql)
        self.assertIn('SET rpt.enable=on;', sql)
        self.assertTrue(sql.endswith(';\n'))

    def test_summary_and_mismatch(self):
        records = []
        for arm, digest in [('off', 'base'), ('anser', 'base'), ('rpt', 'other')]:
            records.append(dict(optimizer='off', query_id=1, arm=arm,
                                phase='warmup', status='ok', digest=digest,
                                error=None))
            for value in [10.0, 20.0]:
                records.append(dict(optimizer='off', query_id=1, arm=arm,
                                    phase='measured', status='ok', error=None,
                                    execution_ms=value * (1 if arm == 'off' else 0.5),
                                    planning_ms=1.0, client_ms=value + 1.0))
        summary = benchmark.summarize(records, [1], ['off'], 2)
        result = summary['optimizers']['off']
        self.assertEqual(result['execution_ms']['off'], 15.0)
        self.assertEqual(result['execution_ms']['rpt'], 7.5)
        self.assertEqual(result['rpt_vs_off']['geomean_ratio'], 0.5)
        self.assertEqual(result['result_mismatches'],
                         [{'query_id': 1, 'arm': 'rpt'}])


if __name__ == '__main__':
    unittest.main()
