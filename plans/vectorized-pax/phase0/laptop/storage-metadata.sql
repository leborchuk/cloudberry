\pset footer off
SELECT 'relation' AS section, c.relname, am.amname, c.reloptions::text,
       pg_total_relation_size(c.oid) AS total_bytes
FROM pg_class c JOIN pg_am am ON am.oid = c.relam
WHERE c.relname LIKE 'hits\_%' OR c.relname LIKE 'lineitem\_sf10\_%'
ORDER BY c.relname;

SELECT 'aoco_anchor' AS section, x.segment_id, x.column_num, a.attname, x.eof
FROM (
  SELECT DISTINCT ON (segment_id) segment_id, segno, column_num, eof
  FROM gp_toolkit.__gp_aocsseg('lineitem_sf10_aoco')
  WHERE tupcount > 0 AND eof > 0
  ORDER BY segment_id, segno, eof
) x JOIN pg_attribute a ON a.attrelid = 'lineitem_sf10_aoco'::regclass
                        AND a.attnum = x.column_num + 1
ORDER BY x.segment_id;

SELECT 'aoco_anchor' AS section, x.segment_id, x.column_num, a.attname, x.eof
FROM (
  SELECT DISTINCT ON (segment_id) segment_id, segno, column_num, eof
  FROM gp_toolkit.__gp_aocsseg('hits_aoco')
  WHERE tupcount > 0 AND eof > 0
  ORDER BY segment_id, segno, eof
) x JOIN pg_attribute a ON a.attrelid = 'hits_aoco'::regclass
                        AND a.attnum = x.column_num + 1
ORDER BY x.segment_id;

SELECT 'pax_anchor' AS section, c.relname, a.attnum - 1 AS column_num,
       a.attname, a.attlen, a.attbyval
FROM pg_class c JOIN pg_attribute a ON a.attrelid = c.oid
WHERE c.relname IN ('lineitem_sf10_pax', 'hits_pax')
  AND (c.relname = 'lineitem_sf10_pax' AND a.attname = 'l_partkey'
       OR c.relname = 'hits_pax' AND a.attname = 'javaenable')
ORDER BY c.relname;

CREATE OR REPLACE FUNCTION pax_get_catalog_rows(rel regclass,
  segment_id out int,
  ptblockname out int,
  pttupcount out int,
  ptblocksize out int,
  ptstatistics out pg_ext_aux.paxauxstats,
  ptvisimapname out name,
  pthastoast out boolean,
  ptisclustered out boolean
)
RETURNS SETOF record
EXECUTE ON ALL SEGMENTS
AS '$libdir/pax', 'pax_get_catalog_rows' LANGUAGE C;

SELECT 'pax_micro_partitions' AS section, rel, segment_id,
       count(*) AS micro_partitions, sum(pttupcount) AS tuples,
       sum(ptblocksize) AS block_bytes
FROM (
  SELECT 'lineitem_sf10_pax'::text AS rel, segment_id, pttupcount, ptblocksize
  FROM pax_get_catalog_rows('lineitem_sf10_pax')
  UNION ALL
  SELECT 'hits_pax', segment_id, pttupcount, ptblocksize
  FROM pax_get_catalog_rows('hits_pax')
) x
GROUP BY rel, segment_id
ORDER BY rel, segment_id;

SELECT 'pax_catalog_sample' AS section, *
FROM pax_get_catalog_rows('hits_pax')
ORDER BY segment_id, ptblockname
LIMIT 6;
