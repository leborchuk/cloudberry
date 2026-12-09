#!/usr/bin/env python3
# Licensed to the Apache Software Foundation (ASF) under one
# or more contributor license agreements.  See the NOTICE file
# distributed with this work for additional information
# regarding copyright ownership.  The ASF licenses this file
# to you under the Apache License, Version 2.0 (the
# "License"); you may not use this file except in compliance
# with the License.  You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing,
# software distributed under the License is distributed on an
# "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
# KIND, either express or implied.  See the License for the
# specific language governing permissions and limitations
# under the License.
"""ClickBench Combined-score calculator for the vectorized_pax plan.

Per-query target ratios plus load and size ratios in, Combined out.
Re-run after every phase with measured ratios (--queries-file).

Definitions (ClickBench methodology):
  per-query ratio = (10ms + t) / (10ms + t_best), 1.0 = as fast as the best
  Hot      = geometric mean of the 43 query ratios (best of runs 2-3)
  Cold     = geometric mean over run 1
  Combined = weighted geometric mean:
             hot 60%, cold 20%, load time 10%, data size 10%

Examples:
  combined_score.py --scenario today
  combined_score.py --scenario review
  combined_score.py --queries-file measured_phase2.json --load 1.2 --size 0.9
  combined_score.py --solve --load 1.5 --size 1.5
"""

import argparse
import json
import math

N_QUERIES = 43
W_HOT, W_COLD, W_LOAD, W_SIZE = 0.6, 0.2, 0.1, 0.1


def geomean(values):
    return math.exp(sum(math.log(v) for v in values) / len(values))


def combined(hot, cold, load, size):
    return math.exp(
        W_HOT * math.log(hot)
        + W_COLD * math.log(cold)
        + W_LOAD * math.log(load)
        + W_SIZE * math.log(size)
    )


def scenario_queries(spec):
    """spec: list of (count, ratio) pairs covering all 43 queries."""
    qs = []
    for count, ratio in spec:
        qs.extend([ratio] * count)
    assert len(qs) == N_QUERIES, f"scenario covers {len(qs)} queries, want {N_QUERIES}"
    return qs


SCENARIOS = {
    # everything stays at the published 15x
    "today": ([(43, 15.0)], 1.0, 1.0),
    # phases 1-2 win their 7 queries outright, the rest stays at 15x
    "phases12": ([(7, 1.0), (36, 15.0)], 1.0, 1.0),
    # v2 doc claim, corrected: 15 queries at 2x, the other 28 at 3x
    "review": ([(15, 2.0), (28, 3.0)], 1.5, 1.5),
    # uniform 2x everywhere including load and size
    "all2": ([(43, 2.0)], 2.0, 2.0),
    # what <=2x Combined actually takes: nearly all queries at 2x,
    # the stragglers paid for by wins under 1.5x, load/size at 1.5x
    "target": ([(38, 2.0), (2, 1.3), (3, 4.0)], 1.5, 1.5),
}


def print_solver(load, size, cold_mult):
    # uniform query ratio r with cold = r * cold_mult:
    # W_HOT*ln r + W_COLD*(ln r + ln cold_mult) + W_LOAD*ln load
    #   + W_SIZE*ln size = ln 2
    r = math.exp(
        (math.log(2.0)
         - W_COLD * math.log(cold_mult)
         - W_LOAD * math.log(load)
         - W_SIZE * math.log(size))
        / (W_HOT + W_COLD)
    )
    print(f"load ratio: {load:.2f}x   size ratio: {size:.2f}x   "
          f"cold: x{cold_mult} of hot")
    print(f"uniform query ratio needed for Combined=2.0: {r:.2f}x")


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--scenario", choices=sorted(SCENARIOS), default=None)
    p.add_argument("--queries-file", help="JSON: {\"q0\": ratio, ...}; "
                   "missing queries use --default-ratio")
    p.add_argument("--default-ratio", type=float, default=15.0)
    p.add_argument("--load", type=float, default=None, help="load-time ratio")
    p.add_argument("--size", type=float, default=None, help="data-size ratio")
    p.add_argument("--cold-mult", type=float, default=1.0,
                   help="cold geomean as a multiple of hot (default 1.0)")
    p.add_argument("--solve", action="store_true",
                   help="print the uniform query ratio needed for Combined<=2 "
                        "given --load/--size/--cold-mult")
    args = p.parse_args()

    if args.scenario:
        spec, s_load, s_size = SCENARIOS[args.scenario]
        queries = scenario_queries(spec)
        load = args.load if args.load is not None else s_load
        size = args.size if args.size is not None else s_size
        print(f"scenario: {args.scenario}")
    elif args.queries_file:
        with open(args.queries_file) as f:
            data = json.load(f)
        queries = [float(data.get(f"q{i}", args.default_ratio))
                   for i in range(N_QUERIES)]
        load = args.load if args.load is not None else 1.0
        size = args.size if args.size is not None else 1.0
        print(f"queries from: {args.queries_file} "
              f"({sum(1 for i in range(N_QUERIES) if f'q{i}' in data)} measured, "
              f"rest at {args.default_ratio})")
    elif args.solve:
        # standalone solver: no query list needed
        load = args.load if args.load is not None else 1.0
        size = args.size if args.size is not None else 1.0
        print_solver(load, size, args.cold_mult)
        return
    else:
        p.error("give --scenario, --queries-file, or --solve")

    hot = geomean(queries)
    cold = hot * args.cold_mult
    comb = combined(hot, cold, load, size)

    print(f"hot geomean:  {hot:6.2f}x")
    print(f"cold geomean: {cold:6.2f}x  (x{args.cold_mult} of hot)")
    print(f"load ratio:   {load:6.2f}x   size ratio: {size:6.2f}x")
    print(f"Combined:     {comb:6.2f}x  {'<= 2x GOAL MET' if comb <= 2.0 else 'above 2x goal'}")

    if args.solve:
        print_solver(load, size, args.cold_mult)


if __name__ == "__main__":
    main()
