SET client_min_messages=WARNING;
DROP TABLE IF EXISTS hits_pax_stats;
CREATE TABLE hits_pax_stats (LIKE hits_pax)
USING pax
WITH (
  compresstype='zstd',
  compresslevel=1,
  minmax_columns='advengineid,userid,eventdate,counterid,isrefresh,dontcounthits,islink,isdownload,traficsourceid,refererhash,urlhash,searchphrase,mobilephonemodel,url,title,referer',
  bloomfilter_columns='userid,refererhash,urlhash'
)
DISTRIBUTED BY (userid);
\timing on
INSERT INTO hits_pax_stats SELECT * FROM hits_pax;
ANALYZE hits_pax_stats;
\timing off
SELECT relname, reloptions, pg_size_pretty(pg_relation_size(oid))
FROM pg_class
WHERE oid IN ('hits_pax'::regclass, 'hits_pax_stats'::regclass)
ORDER BY relname;
SELECT 'hits_pax' AS relation, count(*) FROM hits_pax
UNION ALL
SELECT 'hits_pax_stats', count(*) FROM hits_pax_stats;
