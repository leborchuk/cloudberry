SET client_min_messages = WARNING;
SET timezone = 'UTC';
CREATE TABLE pax_test.vec_index_only (
  id int4,
  event_time timestamp,
  phrase text
) USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_index_only
SELECT i, timestamp '2024-01-01 00:00:00' + i * interval '1 second',
       CASE WHEN i % 5 = 0 THEN '' ELSE chr(96 + i % 5) END
FROM generate_series(1, 20) i;
CREATE INDEX vec_index_only_time_phrase_idx
ON pax_test.vec_index_only (event_time, phrase);
CREATE INDEX vec_index_only_phrase_idx
ON pax_test.vec_index_only (phrase);
CREATE INDEX vec_index_only_nonempty_time_phrase_idx
ON pax_test.vec_index_only (event_time, phrase) WHERE phrase <> '';
CREATE INDEX vec_index_only_nonempty_phrase_idx
ON pax_test.vec_index_only (phrase) WHERE phrase <> '';
ANALYZE pax_test.vec_index_only;

SET optimizer = off;
SET enable_seqscan = off;
EXPLAIN (COSTS OFF)
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY event_time LIMIT 3;
EXPLAIN (COSTS OFF)
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY phrase LIMIT 3;
EXPLAIN (COSTS OFF)
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY event_time, phrase LIMIT 3;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF, SUMMARY OFF)
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY phrase LIMIT 3;
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY event_time LIMIT 3;
EXPLAIN (COSTS OFF)
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase > '' ORDER BY phrase LIMIT 3;

SET optimizer = on;
EXPLAIN (COSTS OFF)
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase > '' ORDER BY phrase LIMIT 3;
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF, SUMMARY OFF)
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase > '' ORDER BY phrase LIMIT 3;

SET optimizer = off;
BEGIN;
DELETE FROM pax_test.vec_index_only WHERE phrase = 'a';
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY phrase LIMIT 3;
ROLLBACK;
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY phrase LIMIT 3;
DELETE FROM pax_test.vec_index_only WHERE phrase = 'a';
SELECT phrase FROM pax_test.vec_index_only
WHERE phrase <> '' ORDER BY phrase LIMIT 3;

DROP TABLE pax_test.vec_index_only;
RESET timezone;
