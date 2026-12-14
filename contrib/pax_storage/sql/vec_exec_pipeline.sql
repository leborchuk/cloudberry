SET client_min_messages = WARNING;
SET timezone = 'UTC';
CREATE TABLE pax_test.vec_pipeline (
  id int4,
  small_value int2,
  large_value int8,
  ratio4 float4,
  ratio8 float8,
  day date,
  ts timestamp,
  key_text text COLLATE "C",
  group_value int4,
  added_null int8
) USING pax DISTRIBUTED BY (id);
SET pax.max_tuples_per_group = 64;
INSERT INTO pax_test.vec_pipeline
SELECT i,
       CASE WHEN i % 11 = 0 THEN NULL ELSE (i % 200 - 100)::int2 END,
       CASE WHEN i % 7 = 0 THEN NULL ELSE i::int8 * 1000000000 END,
       CASE WHEN i % 13 = 0 THEN NULL ELSE (i % 17)::float4 / 3 END,
       CASE WHEN i % 5 = 0 THEN NULL ELSE (i % 19)::float8 / 4 END,
       CASE WHEN i % 3 = 0 THEN NULL ELSE date '1999-12-31' + i % 100 END,
       CASE WHEN i % 4 = 0 THEN NULL ELSE timestamp '2000-01-01' + i * interval '1 second' END,
       CASE WHEN i % 17 = 0 THEN NULL ELSE 'key-' || (i % 23) END,
       CASE WHEN i % 19 = 0 THEN NULL ELSE i % 1000 END,
       NULL
FROM generate_series(1, 3000) i;

SET vec_exec.mode = on;
SET optimizer = off;
EXPLAIN (COSTS OFF)
SELECT count(*), count(small_value), avg(small_value), sum(small_value),
       avg(large_value), sum(large_value), min(day), max(ts)
FROM pax_test.vec_pipeline;
SELECT count(*), count(small_value), sum(small_value), min(small_value),
       max(small_value), avg(large_value), sum(large_value), min(day), max(day),
       min(ts), max(ts)
FROM pax_test.vec_pipeline;
SELECT count(ratio4), avg(ratio4), round(sum(ratio4)::numeric, 2),
       min(ratio4), max(ratio4), avg(ratio8), round(sum(ratio8)::numeric, 2),
       min(ratio8), max(ratio8)
FROM pax_test.vec_pipeline;
SELECT count(*), count(added_null), avg(added_null), sum(added_null),
       min(added_null), max(added_null)
FROM pax_test.vec_pipeline;

EXPLAIN (COSTS OFF)
SELECT count(*), avg(id), sum(large_value)
FROM pax_test.vec_pipeline
WHERE id <> 10 AND small_value IN (-5, 0, 5, NULL);
SELECT count(*), avg(id), sum(large_value)
FROM pax_test.vec_pipeline
WHERE id <> 10 AND small_value IN (-5, 0, 5, NULL);
SELECT count(*) FROM pax_test.vec_pipeline
WHERE key_text LIKE '%key-2%';
SELECT count(*) FROM pax_test.vec_pipeline
WHERE day >= date '2000-01-31' OR (day IS NULL AND id < 10);
SELECT count(*) FROM pax_test.vec_pipeline
WHERE NOT (id < 10 OR id >= 2900);
SELECT count(*) FROM pax_test.vec_pipeline
WHERE id % 10 = 0;

EXPLAIN (COSTS OFF)
SELECT key_text, group_value, count(*), avg(id), sum(large_value),
       min(day), max(ts)
FROM pax_test.vec_pipeline
WHERE id >= 10
GROUP BY key_text, group_value;
SET work_mem = 64;
CREATE TEMP TABLE vec_pipeline_group_stock AS
SELECT key_text, group_value, count(*) AS c, avg(id) AS a,
       sum(large_value) AS s, min(day) AS mn, max(ts) AS mx
FROM pax_test.vec_pipeline GROUP BY key_text, group_value;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_pipeline_group_row AS
SELECT key_text, group_value, count(*) AS c, avg(id) AS a,
       sum(large_value) AS s, min(day) AS mn, max(ts) AS mx
FROM pax_test.vec_pipeline GROUP BY key_text, group_value;
SET vec_exec.mode = on;
SELECT count(*) FROM (
  SELECT * FROM vec_pipeline_group_stock EXCEPT ALL
  SELECT * FROM vec_pipeline_group_row
) difference;
SELECT count(*) FROM (
  SELECT * FROM vec_pipeline_group_row EXCEPT ALL
  SELECT * FROM vec_pipeline_group_stock
) difference;
RESET work_mem;

EXPLAIN (COSTS OFF)
SELECT count(DISTINCT id) FROM pax_test.vec_pipeline;
SELECT count(DISTINCT id) FROM pax_test.vec_pipeline;
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT key_text) FROM pax_test.vec_pipeline;
SELECT count(DISTINCT key_text) FROM pax_test.vec_pipeline;
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT id), count(DISTINCT small_value),
       count(DISTINCT key_text), count(DISTINCT added_null)
FROM pax_test.vec_pipeline;
SELECT count(DISTINCT id), count(DISTINCT small_value),
       count(DISTINCT key_text), count(DISTINCT added_null)
FROM pax_test.vec_pipeline;
SET work_mem = 64;
SELECT count(DISTINCT group_value) FROM pax_test.vec_pipeline;
RESET work_mem;

EXPLAIN (COSTS OFF)
SELECT min(length(key_text)), max(length(key_text)), avg(length(key_text)),
       min(date_trunc('day', ts)), max(date_trunc('day', ts))
FROM pax_test.vec_pipeline;
SELECT min(length(key_text)), max(length(key_text)), avg(length(key_text)),
       min(date_trunc('day', ts)), max(date_trunc('day', ts))
FROM pax_test.vec_pipeline;
SELECT length(key_text), count(*), avg(id)
FROM pax_test.vec_pipeline
GROUP BY length(key_text) ORDER BY length(key_text);
SELECT date_trunc('day', ts), count(*)
FROM pax_test.vec_pipeline
GROUP BY date_trunc('day', ts) ORDER BY date_trunc('day', ts);
SELECT regexp_replace(key_text, 'key-([0-9]+)', 'value-\1'), count(*) AS c
FROM pax_test.vec_pipeline
GROUP BY 1 ORDER BY c DESC, 1 LIMIT 4;
SET enable_groupagg = off;
SET optimizer_enable_groupagg = off;
EXPLAIN (COSTS OFF)
SELECT large_value, day, count(*) AS c FROM pax_test.vec_pipeline
WHERE id >= 10 GROUP BY large_value, day ORDER BY c DESC, large_value, day LIMIT 4 OFFSET 2;
SELECT large_value, day, count(*) AS c FROM pax_test.vec_pipeline
WHERE id >= 10 GROUP BY large_value, day ORDER BY c DESC, large_value, day LIMIT 4 OFFSET 2;
RESET enable_groupagg;
RESET optimizer_enable_groupagg;

EXPLAIN (COSTS OFF)
SELECT id, key_text, large_value FROM pax_test.vec_pipeline
ORDER BY id DESC LIMIT 4;
SELECT id, key_text, large_value FROM pax_test.vec_pipeline
ORDER BY id DESC LIMIT 4;
SELECT id, key_text, large_value FROM pax_test.vec_pipeline
WHERE id >= 10 ORDER BY key_text ASC NULLS LAST, id DESC LIMIT 5;
SELECT id, key_text FROM pax_test.vec_pipeline
ORDER BY length(key_text) DESC, id ASC LIMIT 5;
SELECT id, ts FROM pax_test.vec_pipeline
ORDER BY date_trunc('day', ts) DESC, id ASC LIMIT 5;
SELECT id, key_text FROM pax_test.vec_pipeline
ORDER BY regexp_replace(key_text, 'key-([0-9]+)', 'value-\1') ASC,
       id DESC LIMIT 5;
SELECT id FROM pax_test.vec_pipeline ORDER BY id LIMIT 0;

DELETE FROM pax_test.vec_pipeline WHERE id >= 2990;
SELECT id, key_text FROM pax_test.vec_pipeline ORDER BY id DESC LIMIT 4;

SET optimizer = on;
EXPLAIN (VERBOSE, COSTS OFF)
SELECT count(*), avg(id), sum(large_value), min(day), max(ts)
FROM pax_test.vec_pipeline;
SELECT count(*), avg(id), sum(large_value), min(day), max(ts)
FROM pax_test.vec_pipeline;
EXPLAIN (COSTS OFF)
SELECT count(*), avg(id) FROM pax_test.vec_pipeline WHERE id <> 10;
SELECT count(*), avg(id) FROM pax_test.vec_pipeline WHERE id <> 10;
SELECT count(*), sum(large_value)
FROM pax_test.vec_pipeline WHERE small_value IN (-5, 0, 5, NULL);
SELECT count(*) FROM pax_test.vec_pipeline WHERE key_text LIKE '%key-2%';
SELECT count(*) FROM pax_test.vec_pipeline
WHERE day >= date '2000-01-31' OR (day IS NULL AND id < 10);

EXPLAIN (COSTS OFF)
SELECT key_text, count(*), avg(id), sum(large_value)
FROM pax_test.vec_pipeline WHERE id >= 10 GROUP BY key_text;
SELECT key_text, count(*), avg(id), sum(large_value)
FROM pax_test.vec_pipeline WHERE id >= 10 GROUP BY key_text
ORDER BY key_text NULLS FIRST LIMIT 4;

EXPLAIN (COSTS OFF)
SELECT count(DISTINCT id) FROM pax_test.vec_pipeline;
SELECT count(DISTINCT id) FROM pax_test.vec_pipeline;
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT key_text) FROM pax_test.vec_pipeline;
SELECT count(DISTINCT key_text) FROM pax_test.vec_pipeline;
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT id), count(DISTINCT small_value),
       count(DISTINCT key_text), count(DISTINCT added_null)
FROM pax_test.vec_pipeline;
SELECT count(DISTINCT id), count(DISTINCT small_value),
       count(DISTINCT key_text), count(DISTINCT added_null)
FROM pax_test.vec_pipeline;
SET work_mem = 64;
SELECT count(DISTINCT group_value) FROM pax_test.vec_pipeline;
RESET work_mem;
SELECT min(length(key_text)), max(length(key_text)), avg(length(key_text)),
       min(date_trunc('day', ts)), max(date_trunc('day', ts))
FROM pax_test.vec_pipeline;
SELECT length(key_text), count(*), avg(id)
FROM pax_test.vec_pipeline
GROUP BY length(key_text) ORDER BY length(key_text);
SELECT date_trunc('day', ts), count(*)
FROM pax_test.vec_pipeline
GROUP BY date_trunc('day', ts) ORDER BY date_trunc('day', ts);
SELECT regexp_replace(key_text, 'key-([0-9]+)', 'value-\1'), count(*) AS c
FROM pax_test.vec_pipeline
GROUP BY 1 ORDER BY c DESC, 1 LIMIT 4;
SET enable_groupagg = off;
SET optimizer_enable_groupagg = off;
EXPLAIN (COSTS OFF)
SELECT large_value, day, count(*) AS c FROM pax_test.vec_pipeline
WHERE id >= 10 GROUP BY large_value, day ORDER BY c DESC, large_value, day LIMIT 4 OFFSET 2;
SELECT large_value, day, count(*) AS c FROM pax_test.vec_pipeline
WHERE id >= 10 GROUP BY large_value, day ORDER BY c DESC, large_value, day LIMIT 4 OFFSET 2;
RESET enable_groupagg;
RESET optimizer_enable_groupagg;

EXPLAIN (COSTS OFF)
SELECT id, key_text, large_value FROM pax_test.vec_pipeline
ORDER BY id DESC LIMIT 4;
SELECT id, key_text, large_value FROM pax_test.vec_pipeline
ORDER BY id DESC LIMIT 4;
SELECT id, key_text, large_value FROM pax_test.vec_pipeline
WHERE id >= 10 ORDER BY key_text ASC NULLS LAST, id DESC LIMIT 5;
SELECT id, key_text FROM pax_test.vec_pipeline
ORDER BY length(key_text) DESC, id ASC LIMIT 5;
SELECT id, ts FROM pax_test.vec_pipeline
ORDER BY date_trunc('day', ts) DESC, id ASC LIMIT 5;
SELECT id, key_text FROM pax_test.vec_pipeline
ORDER BY regexp_replace(key_text, 'key-([0-9]+)', 'value-\1') ASC,
       id DESC LIMIT 5;
SELECT id FROM pax_test.vec_pipeline ORDER BY id LIMIT 0;

CREATE TABLE pax_test.vec_pipeline_empty (id int4, value int8)
USING pax DISTRIBUTED BY (id);
SELECT count(*), count(value), avg(value), sum(value), min(value), max(value)
FROM pax_test.vec_pipeline_empty;
SELECT count(DISTINCT value) FROM pax_test.vec_pipeline_empty;
SELECT count(*) FROM pax_test.vec_pipeline_empty WHERE id <> 0;
SELECT count(*) FROM pax_test.vec_pipeline_empty GROUP BY id;
SELECT * FROM pax_test.vec_pipeline_empty ORDER BY id LIMIT 2;

SET vec_exec.mode = off;
DROP TABLE pax_test.vec_pipeline;
DROP TABLE pax_test.vec_pipeline_empty;
RESET timezone;
