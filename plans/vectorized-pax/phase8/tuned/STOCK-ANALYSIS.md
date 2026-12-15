# Stock-plan inventory and vectorization candidates

Current plans come from `grouped/plans.txt` after the simple-count and string-aggregate work. “Stock below” means that one or both planners still use stock operators. Some entries already have a partial vector path or a storage-level min/max gain.

## Recommended order

1. **Completed:** simple final `SUM`/`AVG` and selective filtering for q31–q32 and q41–q42; q43 remains stock.
2. **Completed with parity:** computed string grouping for q29.
3. **Next:** direct winner materialization for narrow top-k, deferred for q25–q27; q27 also needs safe collation abbreviation.
4. **Computed string grouping and gate review:** q15/q17/q18/q19 when string grouping is cheaper.
5. **Dictionary-coded string grouping:** q34–q35 and selective URL/Title groups.
6. **Distributed/grouped distinct:** q06/q09/q11/q14; q10 additionally requires multi-distinct `TupleSplit` work.

## Full inventory

| Query | Current situation | Try vectorization? | Reason and next action |
| --- | --- | --- | --- |
| q06 | `VecDistinct` under Postgres; ORCA stock | **Later** | Exact global distinct requires redistribution. This path was deliberately skipped; revisit distributed distinct separately. |
| q09 | Local `VecDistinct`; ORCA stock | **Later** | Grouped/distributed distinct states and Motion semantics are required. |
| q10 | Stock under both planners | **Not now** | Mixed sum/count/average plus distinct requires `TupleSplit` and distributed distinct support. |
| q11 | Local filtered `VecDistinct`; ORCA stock | **Later** | Text grouped distinct needs distributed finalization and profiling. |
| q12 | Local filtered `VecDistinct`; ORCA stock | **Already partially enabled** | Current measured gain is used. Further work belongs to distributed distinct, not a new local operator. |
| q13 | Postgres stock; ORCA `VecHashAgg` | **Already enabled where profitable** | No urgent new task. A separate simple-count/string-group experiment would be optional. |
| q14 | Local filtered `VecDistinct`; ORCA stock | **Later** | Grouped/distributed distinct is the missing piece. |
| q15 | Stock simple grouped count | **After string-group work** | Composite SearchEngineID/SearchPhrase keys and the string reduction gate dominate. |
| q17 | Stock simple grouped count | **After string-group work** | Composite UserID/SearchPhrase grouping needs cheaper owned string keys. |
| q18 | Stock simple grouped count | **After string-group work** | Same composite string-key issue as q17. |
| q19 | Stock simple grouped count | **Expression support first** | Add `EXTRACT(minute FROM EventTime)`, then reevaluate composite string grouping. |
| q25 | Stock top-k | **Only after direct winner values** | CTID late materialization costs much more than the narrow stock scan. Collation is not the blocker here. |
| q26 | Stock top-k | **Only after direct values + collation keys** | Needs narrow winner materialization and safe libc-compatible collation-aware comparison. |
| q27 | Stock top-k | **Only after direct values + collation keys** | Same as q26, with an additional composite EventTime/SearchPhrase key. |
| q29 | `VecHashAgg` under both planners, parity | **Enabled, no projected gain** | Computed string keys now use an 8x gate. Regexp evaluation still dominates; stock and vector are approximately equal. |
| q31 | Selective `VecFilter` beneath stock final aggregate | **Implemented** | Local time is 18.138ms; projected 0.466s with 3.59x additional speedup required. Native simple finalizers are covered separately by regression tests. |
| q32 | Selective `VecFilter` beneath stock final aggregate | **Implemented** | Local time is 26.723ms; projected 0.998s with 5.49x additional speedup required. |
| q33 | Stock simple grouped count/sum/avg | **Not now** | Nearly unique keys previously caused widened Motion tuples and large spills. Use it as a negative acceptance test for q31–q32 work. |
| q34 | Existing partial HashAgg, stock | **Not now** | High-cardinality URL grouping previously regressed. Needs dictionary coding or substantially cheaper string ownership. |
| q35 | Existing partial HashAgg, stock | **Not now** | Same high-cardinality URL problem as q34; constant `1` does not change it. |
| q37 | Stock grouped URL count, min/max gain | **Later** | Selective PAX pruning already helps. High-cardinality URL grouping needs cheaper string keys. |
| q38 | Stock grouped Title count, min/max gain | **Later** | Same string-grouping issue; selective min/max is already used. |
| q39 | Stock simple grouped URL count, min/max gain | **Later** | Revisit after string grouping improves; current gate is intentional. |
| q40 | Stock simple grouped count with CASE | **Expression support first** | Implement the CASE expression and composite string keys, then benchmark. |
| q41 | Selective `VecFilter` plus min/max | **Implemented, target met** | Local time is 16.371ms; projected 0.019s versus the 0.032s target. |
| q42 | Selective `VecFilter` plus min/max | **Implemented, target met** | Local time is 16.302ms; projected 0.023s versus the 0.024s target. |
| q43 | Stock grouped count, min/max gain | **Keep stock** | The computed `date_trunc` projection experiment was unsafe and removed. Current projection needs 1.79x additional speedup. |

## Why q25–q27 lose while q24 wins

### What VecTopK currently does

For each segment, the executor:

1. reads only filter/sort columns and CTIDs into Arrow batches;
2. applies the filter and retains ten winning rows;
3. sorts the winning CTIDs by PAX block;
4. calls `IndexFetchTuple` for each winner (`vec_exec.cc:1064`);
5. opens the required micro-partition through `PaxIndexScanDesc::OpenMicroPartition` (`pax_scanner.cc:147`);
6. decodes a group through `OrcReader::GetTuple` (`orc_reader.cc:246`).

With three segments, at most 30 winners are fetched. The final stock Sort/Limit restores the required result order.

### The important detail: CTID fetch is not a single-value read

`OrcReader::GetTuple` finds and reads a complete group (`orc_reader.cc:285`). A request for one SearchPhrase value can therefore open an ORC file and decode a whole group of compressed rows and columns.

For example, if 30 winners are spread across 25 blocks, vector execution can perform 25 reader opens and 25 group decodes. Sorting CTIDs by block helps only when several winners share a block. It cannot remove the full-group cost when winners are scattered.

### Narrow q25–q27 versus wide q24

Q25–q27 return only SearchPhrase, with EventTime used for sorting. Their stock scans are already cheap: about 28–45ms locally, including the small top-N sort. The measured vector attempt reached about 142ms for q25 even with an EventTime-only key.

A useful mental model is:

```text
Stock q25:     cheap two-column scan + tiny top-N sort
Vector q25:    Arrow scan/top-k + many full-group CTID fetches
```

Q24 returns all columns. Its stock wide scan costs about 280–320ms, while the vector path costs about 140ms. In that case, avoiding the full wide scan pays for the same expensive late fetches:

```text
Stock q24:     expensive all-column scan
Vector q24:    narrow Arrow scan/top-k + full-group CTID fetches
```

The number of winners is similar. The difference is the cost of the stock scan that vectorization avoids.

### Collation is a second, independent q27 problem

Q25 has an EventTime-only key and still regresses, proving that collation is not the primary late-materialization issue.

Q27 additionally compares SearchPhrase using the database collation. A correct `varstr_cmp` implementation reached **149.165 ms with Postgres** and **137.064 ms with ORCA**. Full locale comparison adds another large cost. Non-C text-ordered top-k therefore remains stock.

### What would change the decision

For q25–q27, direct winner materialization is the first required improvement:

- keep the ten winners' SearchPhrase/EventTime values in the top-k state;
- emit those values directly instead of calling `IndexFetchTuple`;
- use CTID fetching only when the requested projection contains columns not already available in the vector state.

That eliminates full-group reads for narrow projections. Q27 then still needs a safe abbreviated collation-key implementation so most comparisons use an integer prefix and only prefix ties call `varstr_cmp`.

Until those changes exist, q25–q27 should remain stock while q24 keeps its vector path.
