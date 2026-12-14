SET client_min_messages=LOG;
SET optimizer=off;
SET vec_exec.mode=on;
SET pax.enable_debug=on;
\echo q20 stats on
SET pax.enable_sparse_filter=on;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT UserID FROM hits_pax_stats WHERE UserID = 435090932899640449;
\echo q20 stats off
SET pax.enable_sparse_filter=off;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT UserID FROM hits_pax_stats WHERE UserID = 435090932899640449;
\echo q41 stats on
SET pax.enable_sparse_filter=on;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT URLHash, EventDate, COUNT(*) AS PageViews FROM hits_pax_stats WHERE CounterID = 62 AND EventDate >= '2013-07-01' AND EventDate <= '2013-07-31' AND IsRefresh = 0 AND TraficSourceID IN (-1, 6) AND RefererHash = 3594120000172545465 GROUP BY URLHash, EventDate ORDER BY PageViews DESC LIMIT 10 OFFSET 100;
\echo q41 stats off
SET pax.enable_sparse_filter=off;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT URLHash, EventDate, COUNT(*) AS PageViews FROM hits_pax_stats WHERE CounterID = 62 AND EventDate >= '2013-07-01' AND EventDate <= '2013-07-31' AND IsRefresh = 0 AND TraficSourceID IN (-1, 6) AND RefererHash = 3594120000172545465 GROUP BY URLHash, EventDate ORDER BY PageViews DESC LIMIT 10 OFFSET 100;
\echo q42 stats on
SET pax.enable_sparse_filter=on;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT WindowClientWidth, WindowClientHeight, COUNT(*) AS PageViews FROM hits_pax_stats WHERE CounterID = 62 AND EventDate >= '2013-07-01' AND EventDate <= '2013-07-31' AND IsRefresh = 0 AND DontCountHits = 0 AND URLHash = 2868770270353813622 GROUP BY WindowClientWidth, WindowClientHeight ORDER BY PageViews DESC LIMIT 10 OFFSET 10000;
\echo q42 stats off
SET pax.enable_sparse_filter=off;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT WindowClientWidth, WindowClientHeight, COUNT(*) AS PageViews FROM hits_pax_stats WHERE CounterID = 62 AND EventDate >= '2013-07-01' AND EventDate <= '2013-07-31' AND IsRefresh = 0 AND DontCountHits = 0 AND URLHash = 2868770270353813622 GROUP BY WindowClientWidth, WindowClientHeight ORDER BY PageViews DESC LIMIT 10 OFFSET 10000;
