# PAX index-only scans and ClickBench applicability

## Implemented path

PAX B-tree index-only scans now work through the Postgres planner and GPORCA. The planner checks `IndexPath.path.pathtype` when distinguishing index-only paths. The table AM has an `index_tuple_visible` callback for relations without a heap visibility map; PAX implements it with its snapshot-aware manifest and delete-visimap checks. A visible index entry is returned directly from the index without opening or decoding the PAX row. An invisible entry falls back to the normal PAX fetch and visibility check.

The tuned table has these indexes, also created by `setup.sql`:

```sql
CREATE INDEX cb_eventtime_searchphrase_idx
ON hits_pax_tuned (EventTime, SearchPhrase);
CREATE INDEX cb_searchphrase_idx
ON hits_pax_tuned (SearchPhrase);
CREATE INDEX cb_nonempty_eventtime_searchphrase_idx
ON hits_pax_tuned (EventTime, SearchPhrase) WHERE SearchPhrase <> '';
CREATE INDEX cb_nonempty_searchphrase_idx
ON hits_pax_tuned (SearchPhrase) WHERE SearchPhrase <> '';
```

Q25-q27 use the partial indexes through the Postgres planner, with no Sort node and `Heap Fetches: 0`. GPORCA ignores SQL partial indexes, so the original `<>` queries use SeqScan there. The equivalent range predicate `SearchPhrase > ''` uses the regular covering index through GPORCA and also reports zero heap fetches. The benchmark's fast q25-q27 configurations therefore use the Postgres planner; this is a planner coverage limitation, not an executor fallback.

| Query | Direct stock | Current hot | Speedup | Current plan |
| --- | ---: | ---: | ---: | --- |
| q25 | 25.743 ms | 0.900 ms | 28.60x | Partial `(EventTime, SearchPhrase)` index-only scan |
| q26 | 24.457 ms | 0.520 ms | 47.03x | Partial `(SearchPhrase)` index-only scan |
| q27 | 25.697 ms | 0.487 ms | 52.77x | Partial `(EventTime, SearchPhrase)` index-only scan |

The index regression test covers both planners, all three q25-q27 plan shapes, zero-fetch execution, committed deletes, and rollback visibility: `contrib/pax_storage/sql/vec_index_only.sql`.

## Applicability by query

“Candidate” means an index could help but is not currently created or benchmarked. Candidates still require measurement against PAX min/max pruning and vector aggregation. Indexes do not replace aggregation, final sorting by computed counts, Motion, joins, or expression evaluation.

| Query | Assessment |
| --- | --- |
| q01 | No useful B-tree: full-table count without a predicate. |
| q02 | Candidate, low priority: a partial covering index on `AdvEngineID <> 0` could include `ResolutionWidth`; current min/max plus VecAgg is already fast. |
| q03 | No useful B-tree: full-table aggregate. |
| q04 | No useful B-tree: full-table aggregate. |
| q05 | No current benefit: full-column distinct; exploiting sorted `UserID` input would require a distinct/aggregate execution strategy, not just an index. |
| q06 | Same as q05 for `SearchPhrase`. |
| q07 | Candidate, low priority: `EventDate` B-tree can support indexed min/max, but current PAX min/max and VecAgg already avoid expensive row work. |
| q08 | Same partial-index candidate as q02; grouping and final count ordering still dominate if the predicate is not selective. |
| q09 | No useful current B-tree: full `RegionID` grouping with distinct `UserID`; sorted-input aggregation would be a separate optimization. |
| q10 | No useful current B-tree: full grouping with several aggregates and distinct. |
| q11 | Candidate: partial `MobilePhoneModel <> ''` covering index with `UserID` can reduce scanned rows; final distinct aggregation remains. |
| q12 | Candidate similar to q11, with `MobilePhone` also covered. |
| q13 | Already applicable: the current Postgres plan uses the partial `SearchPhrase` index for ordered partial GroupAggregate. ORCA/VecHashAgg remains faster in this run. |
| q14 | Candidate: partial `SearchPhrase` index including `UserID` can reduce rows before exact distinct aggregation. |
| q15 | Candidate: partial `(SearchEngineID, SearchPhrase)` covering index can feed grouped execution; final count ordering remains. |
| q16 | No current benefit: full `UserID` grouping; vector HashAgg already handles the shape. |
| q17 | No current benefit: full `(UserID, SearchPhrase)` grouping and final count ordering. |
| q18 | No current benefit: full grouping; output order follows grouping keys, but aggregation still consumes all rows. |
| q19 | No straightforward B-tree: grouping uses `extract(minute FROM EventTime)` plus full `UserID` and `SearchPhrase`. |
| q20 | Strong candidate: equality on `UserID` is highly selective. Measure a `UserID` B-tree against the existing minmax-pruned 3 ms VecFilter path. |
| q21 | No B-tree for `URL LIKE '%google%'`; a trigram index would be a different access method and is outside the current PAX index-only implementation. |
| q22 | Candidate, limited: partial `SearchPhrase` coverage can reduce rows, but substring URL filtering and text aggregation remain. |
| q23 | Candidate, limited: selective nonempty `SearchPhrase` can use a partial index; substring predicates and wide `Title`, `URL`, `UserID` coverage reduce its appeal. |
| q24 | No index-only scan because it selects `*`. An `EventTime` index would require PAX row fetches after substring filtering; fused VecTopK is the appropriate current path. |
| q25 | Implemented: partial `(EventTime, SearchPhrase)` ordered index-only scan. |
| q26 | Implemented: partial `(SearchPhrase)` ordered index-only scan. |
| q27 | Implemented: partial `(EventTime, SearchPhrase)` ordered index-only scan. |
| q28 | No useful current B-tree: nonempty URL filter plus full `CounterID` aggregation and HAVING; vector aggregation addresses the CPU cost. |
| q29 | No B-tree for the regular expression; grouping also uses the computed key. |
| q30 | No useful B-tree: full-table arithmetic and sums. |
| q31 | Candidate: partial `SearchPhrase` index including `SearchEngineID` and `ClientIP` can reduce input before grouping. |
| q32 | Candidate similar to q31 with `WatchID` and `ClientIP`; high-cardinality aggregation remains the main cost. |
| q33 | No useful current B-tree: full `(WatchID, ClientIP)` grouping. |
| q34 | No useful current B-tree: full URL grouping. |
| q35 | Same as q34; the constant grouping key does not change index usefulness. |
| q36 | No useful current B-tree: full `ClientIP` grouping with arithmetic expressions. |
| q37 | Candidate: composite `(CounterID, EventDate)` index with flag predicates and covered `URL`; compare against min/max pruning before adding it. |
| q38 | Same candidate as q37 with covered `Title`. |
| q39 | Candidate similar to q37, including `IsLink` and `IsDownload` in the predicate; offset 1000 still requires grouped count ordering. |
| q40 | Limited candidate: the shared `CounterID`, `EventDate`, `IsRefresh` predicate is indexable, but the many output columns make a covering index wide. Min/max is preferable on the current table. |
| q41 | Strong selective candidate: `RefererHash` equality combined with `CounterID` and `EventDate`; cover `URLHash`. Current min/max already makes this query fast. |
| q42 | Strong selective candidate: `URLHash` equality combined with `CounterID` and `EventDate`; cover client dimensions. Current min/max already makes this query fast. |
| q43 | Candidate, low priority: shared `(CounterID, EventDate)` predicate is indexable, but `date_trunc` grouping and offset 1000 remain; current min/max pruning addresses most I/O. |

The next index experiments, in expected value order, are q20, q41/q42, q14/q15, and q37-q39. Each must preserve the existing aggregate and plan boundaries and must show a measured win over min/max plus vector execution before becoming part of the tuned setup.
