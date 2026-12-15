SET client_min_messages=WARNING;
DROP TABLE IF EXISTS hits_pax_tuned;
CREATE TABLE hits_pax_tuned (LIKE hits_pax)
USING pax
WITH (
  compresstype='zstd',
  compresslevel=1,
  minmax_columns='advengineid,userid,eventdate,counterid,isrefresh,dontcounthits,islink,isdownload,traficsourceid,refererhash,urlhash'
)
DISTRIBUTED BY (userid);
\timing on
INSERT INTO hits_pax_tuned SELECT * FROM hits_pax;
CREATE INDEX cb_eventtime_searchphrase_idx
ON hits_pax_tuned (EventTime, SearchPhrase);
CREATE INDEX cb_searchphrase_idx
ON hits_pax_tuned (SearchPhrase);
CREATE INDEX cb_nonempty_eventtime_searchphrase_idx
ON hits_pax_tuned (EventTime, SearchPhrase) WHERE SearchPhrase <> '';
CREATE INDEX cb_nonempty_searchphrase_idx
ON hits_pax_tuned (SearchPhrase) WHERE SearchPhrase <> '';
ANALYZE hits_pax_tuned;
\timing off
SELECT relname, reloptions, pg_relation_size(oid) AS bytes
FROM pg_class
WHERE oid IN ('hits_pax'::regclass, 'hits_pax_tuned'::regclass)
ORDER BY relname;
SELECT 'hits_pax' AS relation, count(*) FROM hits_pax
UNION ALL
SELECT 'hits_pax_tuned', count(*) FROM hits_pax_tuned;
