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
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT large_value), count(DISTINCT ratio4),
       count(DISTINCT ratio8), count(DISTINCT day), count(DISTINCT ts)
FROM pax_test.vec_pipeline;
SELECT count(DISTINCT large_value), count(DISTINCT ratio4),
       count(DISTINCT ratio8), count(DISTINCT day), count(DISTINCT ts)
FROM pax_test.vec_pipeline;
SELECT count(DISTINCT length(key_text)), count(DISTINCT id)
FROM pax_test.vec_pipeline WHERE id >= 10;
SET work_mem = 64;
SELECT count(DISTINCT group_value) FROM pax_test.vec_pipeline;
SELECT count(DISTINCT id), count(DISTINCT small_value),
       count(DISTINCT large_value), count(DISTINCT key_text),
       count(DISTINCT added_null)
FROM pax_test.vec_pipeline;
SELECT count(DISTINCT length(key_text)), count(DISTINCT id)
FROM pax_test.vec_pipeline WHERE id >= 10;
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
SELECT count(DISTINCT id), count(DISTINCT small_value),
       count(DISTINCT large_value), count(DISTINCT key_text),
       count(DISTINCT added_null)
FROM pax_test.vec_pipeline;
SELECT count(DISTINCT length(key_text)), count(DISTINCT id)
FROM pax_test.vec_pipeline WHERE id >= 10;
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

SET optimizer = off;
CREATE TABLE pax_test.vec_arithmetic (
  id int4, small_value int2, int_value int4, large_value int8
) USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_arithmetic
SELECT i, (i % 100)::int2, (i % 200 - 100)::int4,
       CASE WHEN i % 7 = 0 THEN NULL ELSE i::int8 END
FROM generate_series(1, 3000) i;
EXPLAIN (COSTS OFF)
SELECT sum(small_value + 1), sum(int_value - 1), avg(large_value * 2),
       min(1 - int_value), max(large_value - 1), sum(int_value * -2)
FROM pax_test.vec_arithmetic;
SELECT sum(small_value + 1), sum(int_value - 1), avg(large_value * 2),
       min(1 - int_value), max(large_value - 1), sum(int_value * -2)
FROM pax_test.vec_arithmetic;
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT small_value + 1) FROM pax_test.vec_arithmetic;
SELECT count(DISTINCT small_value + 1) FROM pax_test.vec_arithmetic;
SET work_mem = 64;
SELECT count(DISTINCT small_value + 1), count(DISTINCT large_value * 2)
FROM pax_test.vec_arithmetic;
RESET work_mem;
DROP TABLE pax_test.vec_arithmetic;

CREATE TABLE pax_test.vec_arithmetic_overflow (
  id int4, small_value int2, int_value int4, large_value int8
) USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_arithmetic_overflow
SELECT 1, 32767, 2147483647, 9223372036854775807
FROM generate_series(1, 3000);
INSERT INTO pax_test.vec_arithmetic_overflow VALUES
  (2, -32768, -2147483648, -9223372036854775808);
SELECT sum(small_value + 1) FROM pax_test.vec_arithmetic_overflow WHERE id = 1;
SELECT sum(int_value + 1) FROM pax_test.vec_arithmetic_overflow WHERE id = 1;
SELECT sum(large_value + 1) FROM pax_test.vec_arithmetic_overflow WHERE id = 1;
SELECT sum(small_value - (-1)) FROM pax_test.vec_arithmetic_overflow WHERE id = 1;
SELECT sum(int_value * 2) FROM pax_test.vec_arithmetic_overflow WHERE id = 1;
SELECT sum(large_value * 2) FROM pax_test.vec_arithmetic_overflow WHERE id = 1;
SELECT sum(small_value * -1) FROM pax_test.vec_arithmetic_overflow WHERE id = 2;
SELECT sum(small_value + CAST(1 AS smallint)) FROM pax_test.vec_arithmetic_overflow WHERE id = 1;
SELECT sum(int_value * -1) FROM pax_test.vec_arithmetic_overflow WHERE id = 2;
SELECT sum(large_value * -1) FROM pax_test.vec_arithmetic_overflow WHERE id = 2;
DROP TABLE pax_test.vec_arithmetic_overflow;

CREATE TABLE pax_test.vec_group_spill (
  id int4, key_value int4, default_text text
) USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_group_spill
SELECT i % 3, i,
       CASE WHEN i % 20 = 0 THEN ''
            WHEN i % 17 = 0 THEN NULL
            ELSE 'key-' || i END
FROM generate_series(1, 3000) i;
ALTER TABLE pax_test.vec_group_spill
ALTER COLUMN key_value SET (n_distinct=1);
ANALYZE pax_test.vec_group_spill;
SET work_mem = 64;
EXPLAIN (COSTS OFF)
SELECT key_value, count(*), sum(id), avg(length(default_text)) AS a,
       min(default_text) AS mn, max(default_text) AS mx
FROM pax_test.vec_group_spill
WHERE default_text <> ''
GROUP BY key_value ORDER BY a DESC LIMIT 5;
EXPLAIN (COSTS OFF)
SELECT key_value, min(default_text), max(default_text), count(*)
FROM pax_test.vec_group_spill
WHERE default_text LIKE '%key-%'
GROUP BY key_value;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_group_spill_stock AS
SELECT key_value, count(*) AS c, sum(id) AS s, avg(length(default_text)) AS a,
       min(default_text) AS mn, max(default_text) AS mx
FROM pax_test.vec_group_spill
WHERE default_text <> ''
GROUP BY key_value;
SET vec_exec.mode = on;
CREATE TEMP TABLE vec_group_spill_vector AS
SELECT key_value, count(*) AS c, sum(id) AS s, avg(length(default_text)) AS a,
       min(default_text) AS mn, max(default_text) AS mx
FROM pax_test.vec_group_spill
WHERE default_text <> ''
GROUP BY key_value;
SELECT (SELECT count(*) FROM vec_group_spill_stock) AS stock_groups,
       (SELECT count(*) FROM vec_group_spill_vector) AS vector_groups,
       (SELECT count(*) FROM (
         SELECT * FROM vec_group_spill_stock EXCEPT ALL
         SELECT * FROM vec_group_spill_vector) difference) AS stock_minus_vector,
       (SELECT count(*) FROM (
         SELECT * FROM vec_group_spill_vector EXCEPT ALL
         SELECT * FROM vec_group_spill_stock) difference) AS vector_minus_stock;
SELECT count(*) FROM pax_test.vec_group_spill
WHERE default_text IN ('key-1', 'key-2', '');
SET gp_workfile_limit_files_per_query = 1;
SELECT key_value, count(*), sum(id), avg(length(default_text))
FROM pax_test.vec_group_spill
WHERE default_text <> ''
GROUP BY key_value;
RESET gp_workfile_limit_files_per_query;
RESET work_mem;
DROP TABLE pax_test.vec_group_spill;
SET optimizer = on;

CREATE TABLE pax_test.vec_distinct_values (
  id int4, ratio4 float4, ratio8 float8, value text, day date
) USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_distinct_values VALUES
  (1, 0, 0, 'a', date '2000-01-01'),
  (2, -0, -0, 'a', date '2000-01-01'),
  (3, 'NaN', 'NaN', 'b', date '2000-01-02'),
  (4, 'NaN', 'NaN', 'b', date '2000-01-02'),
  (5, NULL, NULL, NULL, NULL);
SET work_mem = 64;
SELECT count(DISTINCT ratio4), count(DISTINCT ratio8),
       count(DISTINCT value), count(DISTINCT day)
FROM pax_test.vec_distinct_values;
RESET work_mem;
DROP TABLE pax_test.vec_distinct_values;

SET optimizer = off;
CREATE TABLE pax_test.vec_string (
  id int4, sort_value int4, text_value text, wide_value text
) USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_string
SELECT i, (i * 37) % 3001,
       CASE WHEN i % 17 = 0 THEN NULL
            WHEN i % 20 = 0 THEN ''
            WHEN i % 10 = 0 THEN 'prefix-google-' || i
            WHEN i % 15 = 0 THEN 'Гугл-' || i
            ELSE 'ASCII-' || i END,
       repeat(md5(i::text), 4)
FROM generate_series(1, 3000) i;
EXPLAIN (COSTS OFF)
SELECT * FROM pax_test.vec_string
WHERE text_value LIKE '%google%' ORDER BY sort_value LIMIT 3;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_string_topk_stock AS
SELECT * FROM pax_test.vec_string
WHERE text_value LIKE '%google%' ORDER BY sort_value LIMIT 3;
SET vec_exec.mode = on;
CREATE TEMP TABLE vec_string_topk_vector AS
SELECT * FROM pax_test.vec_string
WHERE text_value LIKE '%google%' ORDER BY sort_value LIMIT 3;
SELECT (SELECT count(*) FROM vec_string_topk_stock) AS stock_rows,
       (SELECT count(*) FROM vec_string_topk_vector) AS vector_rows,
       (SELECT count(*) FROM (
         SELECT * FROM vec_string_topk_stock EXCEPT ALL
         SELECT * FROM vec_string_topk_vector) difference) AS stock_minus_vector,
       (SELECT count(*) FROM (
         SELECT * FROM vec_string_topk_vector EXCEPT ALL
         SELECT * FROM vec_string_topk_stock) difference) AS vector_minus_stock;
EXPLAIN (COSTS OFF)
SELECT count(*) FROM pax_test.vec_string WHERE text_value LIKE '%google%';
SELECT count(*) FROM pax_test.vec_string WHERE text_value LIKE '%google%';
SET gp_enable_multiphase_agg = off;
EXPLAIN (COSTS OFF)
SELECT text_value, min(wide_value), count(*) AS c
FROM pax_test.vec_string WHERE text_value LIKE '%google%'
GROUP BY text_value;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_string_group_stock AS
SELECT text_value, min(wide_value) AS mn, count(*) AS c
FROM pax_test.vec_string WHERE text_value LIKE '%google%'
GROUP BY text_value;
SET vec_exec.mode = on;
CREATE TEMP TABLE vec_string_group_vector AS
SELECT text_value, min(wide_value) AS mn, count(*) AS c
FROM pax_test.vec_string WHERE text_value LIKE '%google%'
GROUP BY text_value;
SELECT (SELECT count(*) FROM vec_string_group_stock) AS stock_groups,
       (SELECT count(*) FROM vec_string_group_vector) AS vector_groups,
       (SELECT count(*) FROM (
         SELECT * FROM vec_string_group_stock EXCEPT ALL
         SELECT * FROM vec_string_group_vector) difference) AS stock_minus_vector,
       (SELECT count(*) FROM (
         SELECT * FROM vec_string_group_vector EXCEPT ALL
         SELECT * FROM vec_string_group_stock) difference) AS vector_minus_stock;
RESET gp_enable_multiphase_agg;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_string_length_stock AS
SELECT count(text_value) AS c, sum(length(text_value)) AS s,
       avg(length(text_value)) AS a, min(length(text_value)) AS mn,
       max(length(text_value)) AS mx,
       min(text_value) AS min_text, max(text_value) AS max_text
FROM pax_test.vec_string;
SET vec_exec.mode = on;
CREATE TEMP TABLE vec_string_length_vector AS
SELECT count(text_value) AS c, sum(length(text_value)) AS s,
       avg(length(text_value)) AS a, min(length(text_value)) AS mn,
       max(length(text_value)) AS mx,
       min(text_value) AS min_text, max(text_value) AS max_text
FROM pax_test.vec_string;
SELECT (SELECT count(*) FROM (
         SELECT * FROM vec_string_length_stock EXCEPT ALL
         SELECT * FROM vec_string_length_vector) difference) AS stock_minus_vector,
       (SELECT count(*) FROM (
         SELECT * FROM vec_string_length_vector EXCEPT ALL
         SELECT * FROM vec_string_length_stock) difference) AS vector_minus_stock;
EXPLAIN (COSTS OFF)
SELECT text_value FROM pax_test.vec_string
ORDER BY length(text_value) DESC NULLS LAST, id ASC LIMIT 4;
SELECT text_value, length(text_value) FROM pax_test.vec_string
ORDER BY length(text_value) DESC NULLS LAST, id ASC LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT text_value FROM pax_test.vec_string
WHERE text_value <> '' ORDER BY text_value, sort_value LIMIT 4;
SELECT text_value FROM pax_test.vec_string
WHERE text_value <> '' ORDER BY text_value, sort_value LIMIT 4;
EXPLAIN (COSTS OFF)
SELECT * FROM pax_test.vec_string
WHERE text_value LIKE '%go%gle%' ORDER BY sort_value LIMIT 3;
DROP TABLE pax_test.vec_string;
SET optimizer = on;

SET optimizer = off;
CREATE TABLE pax_test.vec_simple_count (id int4, value int8)
USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_simple_count
SELECT i, CASE WHEN i % 7 = 0 THEN NULL ELSE i::int8 END
FROM generate_series(1, 3000) i;
ALTER TABLE pax_test.vec_simple_count ALTER COLUMN id SET (n_distinct=1);
ANALYZE pax_test.vec_simple_count;
SET work_mem = 64;
EXPLAIN (COSTS OFF)
SELECT id, count(*), count(value) FROM pax_test.vec_simple_count GROUP BY id;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_simple_count_stock AS
SELECT id, count(*) AS c, count(value) AS cv
FROM pax_test.vec_simple_count GROUP BY id;
SET vec_exec.mode = on;
CREATE TEMP TABLE vec_simple_count_vector AS
SELECT id, count(*) AS c, count(value) AS cv
FROM pax_test.vec_simple_count GROUP BY id;
SELECT (SELECT count(*) FROM vec_simple_count_stock) AS stock_groups,
       (SELECT count(*) FROM vec_simple_count_vector) AS vector_groups,
       (SELECT count(*) FROM (
         SELECT * FROM vec_simple_count_stock EXCEPT ALL
         SELECT * FROM vec_simple_count_vector) difference) AS stock_minus_vector,
       (SELECT count(*) FROM (
         SELECT * FROM vec_simple_count_vector EXCEPT ALL
         SELECT * FROM vec_simple_count_stock) difference) AS vector_minus_stock;
RESET work_mem;
DROP TABLE pax_test.vec_simple_count;

CREATE TABLE pax_test.vec_simple_numeric (
  id int4, small_value int2, int_value int4, large_value int8,
  ratio4 float4, ratio8 float8
) USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_simple_numeric
SELECT i,
       CASE WHEN i % 7 = 0 THEN NULL ELSE (i % 100 - 50)::int2 END,
       CASE WHEN i % 7 = 0 THEN NULL ELSE (i % 1000 - 500)::int4 END,
       CASE WHEN i % 7 = 0 THEN NULL ELSE i::int8 * 1000000000 END,
       CASE WHEN i % 7 = 0 THEN NULL ELSE (i % 13)::float4 / 3 END,
       CASE WHEN i % 7 = 0 THEN NULL ELSE (i % 17)::float8 / 4 END
FROM generate_series(1, 3000) i;
ALTER TABLE pax_test.vec_simple_numeric ALTER COLUMN id SET (n_distinct=1);
ANALYZE pax_test.vec_simple_numeric;
SET work_mem = 64;
EXPLAIN (COSTS OFF)
SELECT id, sum(small_value), avg(small_value), sum(int_value), avg(int_value),
       sum(large_value), avg(large_value)
FROM pax_test.vec_simple_numeric GROUP BY id;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_simple_numeric_stock AS
SELECT id, sum(small_value) AS ss, avg(small_value) AS sa,
       sum(int_value) AS si, avg(int_value) AS ai,
       sum(large_value) AS sl, avg(large_value) AS al
FROM pax_test.vec_simple_numeric GROUP BY id;
SET vec_exec.mode = on;
CREATE TEMP TABLE vec_simple_numeric_vector AS
SELECT id, sum(small_value) AS ss, avg(small_value) AS sa,
       sum(int_value) AS si, avg(int_value) AS ai,
       sum(large_value) AS sl, avg(large_value) AS al
FROM pax_test.vec_simple_numeric GROUP BY id;
SELECT (SELECT count(*) FROM vec_simple_numeric_stock) AS stock_groups,
       (SELECT count(*) FROM vec_simple_numeric_vector) AS vector_groups,
       (SELECT count(*) FROM (
         SELECT * FROM vec_simple_numeric_stock EXCEPT ALL
         SELECT * FROM vec_simple_numeric_vector) difference) AS stock_minus_vector,
       (SELECT count(*) FROM (
         SELECT * FROM vec_simple_numeric_vector EXCEPT ALL
         SELECT * FROM vec_simple_numeric_stock) difference) AS vector_minus_stock;
RESET work_mem;
SET vec_exec.mode = off;
CREATE TEMP TABLE vec_simple_float_stock AS
SELECT id, sum(ratio4) AS s4, avg(ratio4) AS a4,
       sum(ratio8) AS s8, avg(ratio8) AS a8
FROM pax_test.vec_simple_numeric GROUP BY id;
SET vec_exec.mode = on;
CREATE TEMP TABLE vec_simple_float_vector AS
SELECT id, sum(ratio4) AS s4, avg(ratio4) AS a4,
       sum(ratio8) AS s8, avg(ratio8) AS a8
FROM pax_test.vec_simple_numeric GROUP BY id;
SELECT (SELECT count(*) FROM (
         SELECT * FROM vec_simple_float_stock EXCEPT ALL
         SELECT * FROM vec_simple_float_vector) difference) AS stock_minus_vector,
       (SELECT count(*) FROM (
         SELECT * FROM vec_simple_float_vector EXCEPT ALL
         SELECT * FROM vec_simple_float_stock) difference) AS vector_minus_stock;
DROP TABLE pax_test.vec_simple_numeric;
SET optimizer = on;

CREATE TABLE pax_test.vec_pipeline_empty (id int4, value int8)
USING pax DISTRIBUTED BY (id);
SELECT count(*), count(value), avg(value), sum(value), min(value), max(value)
FROM pax_test.vec_pipeline_empty;
SELECT sum(value), avg(value) FROM pax_test.vec_pipeline_empty;
SELECT count(DISTINCT value) FROM pax_test.vec_pipeline_empty;
SELECT count(*) FROM pax_test.vec_pipeline_empty WHERE id <> 0;
SELECT count(*) FROM pax_test.vec_pipeline_empty GROUP BY id;
SELECT * FROM pax_test.vec_pipeline_empty ORDER BY id LIMIT 2;

SET vec_exec.mode = off;
DROP TABLE pax_test.vec_pipeline;
DROP TABLE pax_test.vec_pipeline_empty;
RESET timezone;
