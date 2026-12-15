SET client_min_messages=WARNING;
DROP TABLE IF EXISTS hits_pax_minmax;
CREATE TABLE hits_pax_minmax (LIKE hits_pax)
USING pax
WITH (
  compresstype='zstd', compresslevel=1,
  minmax_columns='advengineid,userid,eventdate,counterid,isrefresh,dontcounthits,islink,isdownload,traficsourceid,refererhash,urlhash,searchphrase,mobilephonemodel,url,title,referer'
)
DISTRIBUTED BY (userid);
INSERT INTO hits_pax_minmax SELECT * FROM hits_pax;
ANALYZE hits_pax_minmax;
DROP TABLE IF EXISTS hits_pax_bloom;
CREATE TABLE hits_pax_bloom (LIKE hits_pax)
USING pax
WITH (
  compresstype='zstd', compresslevel=1,
  bloomfilter_columns='userid,refererhash,urlhash'
)
DISTRIBUTED BY (userid);
INSERT INTO hits_pax_bloom SELECT * FROM hits_pax;
ANALYZE hits_pax_bloom;
SELECT relname, pg_relation_size(oid) AS bytes
FROM pg_class
WHERE oid IN ('hits_pax'::regclass, 'hits_pax_minmax'::regclass,
              'hits_pax_bloom'::regclass, 'hits_pax_stats'::regclass)
ORDER BY relname;
