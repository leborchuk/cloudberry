# Projection against published Cloudberry and ClickHouse results

This is a scenario projection, not a full-scale measurement. Published Cloudberry hot times are divided by the best local speedup only when the current plan contains `VecAgg` or `VecTopK`; all stock-plan shapes use 1.0x. The target is `2 * ClickHouse hot time` on c8g.metal-48xl.

Sources: [Cloudberry 2026-05-17](https://github.com/ClickHouse/ClickBench/blob/main/cloudberry/results/20260517/c8g.metal-48xl.json), [ClickHouse 2026-05-16](https://github.com/ClickHouse/ClickBench/blob/main/clickhouse/results/20260516/c8g.metal-48xl.json), and the post-review local full suite.

| Query | Published CB (s) | Projected (s) | ClickHouse (s) | Additional speedup to 2x | Active path | Required work |
| --- | ---: | ---: | ---: | ---: | --- | --- |
| q01 | 1.083 | 0.065 | 0.001 | 32.54x | off | dispatch/gang overhead; aggregate kernels |
| q02 | 0.231 | 0.044 | 0.009 | 2.44x | off | dispatch/gang overhead; aggregate kernels |
| q03 | 1.242 | 0.073 | 0.010 | 3.66x | off | dispatch/gang overhead; aggregate kernels |
| q04 | 0.825 | 0.107 | 0.010 | 5.36x | off | dispatch/gang overhead; aggregate kernels |
| q05 | 2.163 | 2.163 | 0.057 | 18.97x | stock | bounded exact distinct |
| q06 | 2.741 | 2.741 | 0.071 | 19.30x | stock | bounded exact distinct |
| q07 | 0.853 | 0.110 | 0.007 | 7.88x | on | dispatch overhead; grouped aggregate |
| q08 | 0.237 | 0.237 | 0.014 | 8.46x | stock | bounded grouped/distinct; string keys |
| q09 | 4.113 | 4.113 | 0.209 | 9.84x | stock | bounded grouped/distinct; string keys |
| q10 | 4.724 | 4.724 | 0.215 | 10.99x | stock | bounded grouped/distinct; string keys |
| q11 | 0.785 | 0.785 | 0.085 | 4.62x | stock | bounded grouped/distinct; string keys |
| q12 | 0.787 | 0.787 | 0.076 | 5.18x | stock | bounded grouped/distinct; string keys |
| q13 | 1.800 | 1.800 | 0.081 | 11.11x | stock | bounded grouped/distinct; string keys |
| q14 | 2.766 | 2.766 | 0.106 | 13.05x | stock | bounded grouped/distinct; string keys |
| q15 | 1.761 | 1.761 | 0.090 | 9.78x | stock | bounded grouped/distinct; string keys |
| q16 | 2.808 | 2.808 | 0.061 | 23.02x | stock | bounded grouped/distinct; string keys |
| q17 | 3.797 | 3.797 | 0.141 | 13.46x | stock | bounded grouped/distinct; string keys |
| q18 | 1.845 | 1.845 | 0.114 | 8.09x | stock | bounded grouped/distinct; string keys |
| q19 | 6.773 | 6.773 | 0.239 | 14.17x | stock | bounded grouped/distinct; string keys |
| q20 | 0.250 | 0.250 | 0.002 | 62.50x | stock | collation-correct LIKE; filtered aggregate |
| q21 | 1.710 | 1.710 | 0.071 | 12.04x | stock | LIKE; text min/max; string grouping |
| q22 | 1.815 | 1.815 | 0.025 | 36.30x | stock | LIKE; text min/max; string grouping |
| q23 | 2.501 | 2.501 | 0.094 | 13.30x | stock | fused filter/top-k; late materialization |
| q24 | 7.778 | 7.778 | 0.076 | 51.17x | stock | fused filter/top-k; late materialization |
| q25 | 1.221 | 1.221 | 0.046 | 13.27x | stock | fused filter/top-k; late materialization |
| q26 | 0.817 | 0.817 | 0.037 | 11.04x | stock | fused filter/top-k; late materialization |
| q27 | 1.146 | 1.146 | 0.028 | 20.46x | stock | shared expressions; regex; string grouping |
| q28 | 3.585 | 3.585 | 0.048 | 37.34x | stock | shared expressions; regex; string grouping |
| q29 | 28.002 | 28.002 | 0.743 | 18.84x | stock | arithmetic projection; 90-sum kernels |
| q30 | 7.032 | 7.032 | 0.069 | 50.96x | stock | bounded grouped/string/arithmetic keys |
| q31 | 1.138 | 1.138 | 0.065 | 8.75x | stock | bounded grouped/string/arithmetic keys |
| q32 | 1.756 | 1.756 | 0.091 | 9.65x | stock | bounded grouped/string/arithmetic keys |
| q33 | 7.926 | 7.926 | 0.364 | 10.89x | stock | bounded grouped/string/arithmetic keys |
| q34 | 7.572 | 7.572 | 0.305 | 12.41x | stock | bounded grouped/string/arithmetic keys |
| q35 | 8.012 | 8.012 | 0.371 | 10.80x | stock | bounded grouped/string/arithmetic keys |
| q36 | 3.690 | 3.690 | 0.049 | 37.65x | stock | bounded grouped/string/arithmetic keys |
| q37 | 0.081 | 0.081 | 0.048 | 1.00x | stock | preserve selective paths; grouped filters/offsets |
| q38 | 0.056 | 0.056 | 0.029 | 1.00x | stock | preserve selective paths; grouped filters/offsets |
| q39 | 0.110 | 0.110 | 0.024 | 2.29x | stock | preserve selective paths; grouped filters/offsets |
| q40 | 0.105 | 0.105 | 0.104 | 1.00x | stock | preserve selective paths; grouped filters/offsets |
| q41 | 0.051 | 0.051 | 0.016 | 1.59x | stock | preserve selective paths; grouped filters/offsets |
| q42 | 0.055 | 0.055 | 0.012 | 2.29x | stock | preserve selective paths; grouped filters/offsets |
| q43 | 0.062 | 0.062 | 0.011 | 2.82x | stock | preserve selective paths; grouped filters/offsets |

## Score projection

- Queries at or below 2x ClickHouse: **3/43**.
- Hot geometric-mean ratio: **18.03x -> 14.02x**.
- Combined ratio: **13.06x -> 10.68x**.
- Load time ratio: **2.33x**; data-size ratio: **2.38x**.
- The projected cold score applies each active query's measured hot speedup to its published cold time. Load time and data size stay at the published Cloudberry values because PAX load and size were not measured here.

## Priority order

1. **Fixed query overhead:** q01 and q20 remain 32.5x and 62.5x away even before considering most kernels. Measure and reduce gang creation, dispatch, Motion startup, and fresh-session costs. A pooler belongs in a separately declared tuned entry if the benchmark rules allow it.
2. **Closest queries:** q41 needs 1.59x; q02 needs 2.44x; q39 and q42 need 2.29x; q43 needs 2.82x; q03 needs 3.66x. These are the first candidates for targeted profiling.
3. **Grouped and distinct queries:** q05-q19 and q30-q36 need exact, memory-bounded grouping and distinct execution, cheaper string keys, and no added aggregation stages. The required multipliers range from 4.62x to 50.96x.
4. **Top-k and expressions:** q23-q29 need actual filter/top-k fusion, shared expression projection, arithmetic kernels, and late materialization. The current stock fallback is assigned no speedup.
5. **Load and storage:** the published load-time and data-size ratios are both above 2x. They need independent PAX measurements and optimization to restore Combined-score headroom.
