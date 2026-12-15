SET client_min_messages = WARNING;
SET timezone = 'UTC';
CREATE TABLE pax_test.vec_agg_shapes (
  id int4,
  userid int8,
  regionid int4,
  watchid int8,
  clientip int8,
  advengineid int4,
  resolutionwidth int4,
  isrefresh int4,
  eventtime timestamp,
  searchphrase text,
  url text,
  traficsourceid int4,
  searchengineid int4,
  counterid int4,
  eventdate date,
  referer text
) USING pax DISTRIBUTED BY (userid);
INSERT INTO pax_test.vec_agg_shapes
SELECT i, i % 1000, i % 7, i, i % 2000, i % 3, 800 + i % 5, 0,
       timestamp '2013-07-14 00:00:00' + (i % 120) * interval '1 minute',
       CASE WHEN i % 5 = 0 THEN '' ELSE 'phrase-' || (i % 31) END,
       'https://example.com/' || i,
       i % 4, i % 3, 62, date '2013-07-14' + i % 2,
       CASE WHEN i % 2 = 0 THEN 'example.com' ELSE 'other.com' END
FROM generate_series(1, 3000) i;
ANALYZE pax_test.vec_agg_shapes;
SET vec_exec.mode = on;
SET work_mem = '1GB';

SET optimizer = on;
EXPLAIN (COSTS OFF)
SELECT regionid, sum(advengineid), count(*) AS c, avg(resolutionwidth),
       count(DISTINCT userid)
FROM pax_test.vec_agg_shapes GROUP BY regionid ORDER BY c DESC LIMIT 4;
SELECT regionid, sum(advengineid), count(*) AS c, avg(resolutionwidth),
       count(DISTINCT userid)
FROM pax_test.vec_agg_shapes GROUP BY regionid ORDER BY c DESC, regionid LIMIT 4;

SET optimizer = off;
EXPLAIN (COSTS OFF)
SELECT userid, searchphrase, count(*) AS c FROM pax_test.vec_agg_shapes
GROUP BY userid, searchphrase ORDER BY c DESC LIMIT 4;
SELECT userid, searchphrase, count(*) AS c FROM pax_test.vec_agg_shapes
GROUP BY userid, searchphrase ORDER BY c DESC, userid, searchphrase LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT userid, searchphrase, count(*) FROM pax_test.vec_agg_shapes
GROUP BY userid, searchphrase LIMIT 4;
SELECT userid, searchphrase, count(*) FROM pax_test.vec_agg_shapes
GROUP BY userid, searchphrase ORDER BY userid, searchphrase LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT userid, extract(minute FROM eventtime) AS m, searchphrase, count(*) AS c
FROM pax_test.vec_agg_shapes GROUP BY userid, m, searchphrase
ORDER BY c DESC LIMIT 4;
SELECT userid, extract(minute FROM eventtime) AS m, searchphrase, count(*) AS c
FROM pax_test.vec_agg_shapes GROUP BY userid, m, searchphrase
ORDER BY c DESC, userid, m, searchphrase LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT watchid, clientip, count(*) AS c, sum(isrefresh), avg(resolutionwidth)
FROM pax_test.vec_agg_shapes GROUP BY watchid, clientip
ORDER BY c DESC LIMIT 4;
SELECT watchid, clientip, count(*) AS c, sum(isrefresh), avg(resolutionwidth)
FROM pax_test.vec_agg_shapes GROUP BY watchid, clientip
ORDER BY c DESC, watchid, clientip LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT url, count(*) AS c FROM pax_test.vec_agg_shapes
GROUP BY url ORDER BY c DESC LIMIT 4;
SELECT url, count(*) AS c FROM pax_test.vec_agg_shapes
GROUP BY url ORDER BY c DESC, url LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT 1, url, count(*) AS c FROM pax_test.vec_agg_shapes
GROUP BY 1, url ORDER BY c DESC LIMIT 4;
SELECT 1, url, count(*) AS c FROM pax_test.vec_agg_shapes
GROUP BY 1, url ORDER BY c DESC, url LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT traficsourceid, searchengineid, advengineid,
       CASE WHEN searchengineid = 0 AND advengineid = 0 THEN referer ELSE '' END AS src,
       url AS dst, count(*) AS pageviews
FROM pax_test.vec_agg_shapes
WHERE counterid = 62 AND eventdate >= '2013-07-01'
  AND eventdate <= '2013-07-31' AND isrefresh = 0
GROUP BY traficsourceid, searchengineid, advengineid, src, dst
ORDER BY pageviews DESC LIMIT 4;
SELECT traficsourceid, searchengineid, advengineid,
       CASE WHEN searchengineid = 0 AND advengineid = 0 THEN referer ELSE '' END AS src,
       url AS dst, count(*) AS pageviews
FROM pax_test.vec_agg_shapes
WHERE counterid = 62 AND eventdate >= '2013-07-01'
  AND eventdate <= '2013-07-31' AND isrefresh = 0
GROUP BY traficsourceid, searchengineid, advengineid, src, dst
ORDER BY pageviews DESC, traficsourceid, searchengineid, advengineid, src, dst
LIMIT 4;

RESET work_mem;
DROP TABLE pax_test.vec_agg_shapes;
RESET timezone;
