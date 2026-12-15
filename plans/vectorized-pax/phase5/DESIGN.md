# Phase 5 top-k and late materialization design

## Plan shape

The matcher recognizes `Limit -> Sort -> SeqScan(pax)` and `Limit -> Gather Motion -> Sort -> SeqScan(pax)`. A constant `LIMIT`, no offset, direct supported sort columns, and no unsupported scan qualification are required. The SeqScan becomes a top-k vector region. Existing Sort/Limit/Motion nodes remain in place and produce the final global order and count.

Postgres normally supplies a segment-local Limit. ORCA may leave only the coordinator Limit; the rewrite propagates its constant through Gather Motion to the segment region. Each segment retains at most `LIMIT` rowids, so global top-k remains a subset of the union of segment top-k results.

## Bounded selection

The initial scan projects filter columns, sort columns, and an internal CTID batch column. It does not read the remaining output columns. Native comparators implement PostgreSQL direction, NULLS FIRST/LAST, floating-point NaN order, and C-collated string order. A bounded heap stores the winning rowids and copied sort keys. Ties may be returned in any order, as in the stock plan without a unique ordering key.

## Fetch and visibility

A rowid is PAX's existing CTID: micro-partition block number plus physical tuple offset. The batch adapter already produces the same encoded value used by PAX index fetching. After selection, the region calls the PAX index-fetch entry point for each winner and asks for the complete result slot. This reopens only micro-partitions containing winners and reads only those rows.

The fetch uses the original query snapshot. `PaxIndexScanDesc::FetchTuple` checks micro-partition visibility and tuple visibility again before returning a row. Thus a row moved or hidden by concurrent reorganization is not returned solely because its old batch rowid was selected. If a selected row fails this recheck, execution raises an error rather than returning an incomplete top-k result. Normal delete visibility is rechecked by the existing fetch path; reorganization behavior still needs isolation coverage.

The region returns the selected rows in heap order. Stock Sort and Limit determine the externally visible order and final global winners. An invisible fetch produces no slot; regression coverage includes deleted rows and repeated rescans.

## Validation

Compare stock and vector results for ascending/descending and multi-key sorts, nulls, strings, duplicate keys, limits larger/smaller than a group, deleted rows, empty tables, and both planners. Explain must show `VecTopK` and late-materialization fetch. Measure decoded-column counts and end-to-end latency on ClickBench q23-q26 shapes; retaining the stock Sort/Limit keeps the optimization local and exact.
