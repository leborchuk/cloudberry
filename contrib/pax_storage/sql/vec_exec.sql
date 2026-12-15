SET client_min_messages = WARNING;
SET timezone = 'UTC';
CREATE TABLE pax_test.vec_exec (
  id int4,
  small_value int2,
  large_value int8,
  flag bool,
  ratio float8,
  day date,
  ts timestamp,
  tstz timestamptz,
  string_value text,
  varchar_value varchar(20),
  char_value char(4),
  numeric_value numeric
) USING pax DISTRIBUTED BY (id);

SET pax.max_tuples_per_group = 128;
INSERT INTO pax_test.vec_exec
SELECT i,
       CASE WHEN i % 5 = 0 THEN NULL ELSE (i % 100)::int2 END,
       i::int8 * 1000000000,
       CASE WHEN i % 3 = 0 THEN NULL ELSE i % 2 = 0 END,
       i::float8 / 4,
       date '2000-01-01' + (i % 100),
       timestamp '2000-01-01 00:00:00' + (i % 100) * interval '1 second',
       timestamptz '2000-01-01 00:00:00+00' + (i % 100) * interval '1 second',
       CASE WHEN i % 7 = 0 THEN NULL ELSE 'value-' || i END,
       'varchar-' || i,
       'c' || (i % 10),
       i::numeric / 10
FROM generate_series(1, 300) i;
UPDATE pax_test.vec_exec
SET char_value = CASE WHEN id % 10 = 1 THEN 'x'
                      WHEN id % 10 = 2 THEN 'xy'
                      WHEN id % 10 = 3 THEN 'xyz'
                      ELSE char_value END;

SET vec_exec.mode = on;
SET optimizer = off;
EXPLAIN (COSTS OFF) SELECT count(*) FROM pax_test.vec_exec;
EXPLAIN (VERBOSE, COSTS OFF) SELECT count(*) FROM pax_test.vec_exec;
SELECT count(*) FROM pax_test.vec_exec;
EXPLAIN (COSTS OFF) SELECT id, string_value, day FROM pax_test.vec_exec
WHERE id % 10 = 0 ORDER BY id;
SELECT id, small_value, flag, ratio, day, ts, tstz, string_value,
       varchar_value, char_value, octet_length(char_value) AS char_bytes
FROM pax_test.vec_exec WHERE id % 25 = 0 ORDER BY id;
SELECT count(*) FROM pax_test.vec_exec WHERE string_value = 'absent';
EXPLAIN (COSTS OFF) SELECT count(*) FROM pax_test.vec_exec WHERE char_value = 'x';
SELECT count(*) FROM pax_test.vec_exec WHERE char_value = 'x';
SELECT min(length(char_value)), max(length(char_value)) FROM pax_test.vec_exec;
SELECT char_value, count(*) FROM pax_test.vec_exec GROUP BY char_value
ORDER BY char_value LIMIT 2;
SELECT count(DISTINCT char_value) FROM pax_test.vec_exec;
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT flag), count(DISTINCT small_value),
       count(DISTINCT large_value), count(DISTINCT string_value)
FROM pax_test.vec_exec;
SELECT count(DISTINCT flag), count(DISTINCT small_value),
       count(DISTINCT large_value), count(DISTINCT string_value)
FROM pax_test.vec_exec;
EXPLAIN (COSTS OFF) SELECT char_value FROM pax_test.vec_exec
ORDER BY char_value LIMIT 2;
SELECT char_value FROM pax_test.vec_exec ORDER BY char_value LIMIT 2;
EXPLAIN (COSTS OFF) SELECT id, numeric_value FROM pax_test.vec_exec WHERE id = 1;
SELECT id, numeric_value FROM pax_test.vec_exec WHERE id = 1;
SELECT count(*) FROM pax_test.vec_exec a JOIN pax_test.vec_exec b ON a.id = b.id;
SET plan_cache_mode = force_generic_plan;
PREPARE vec_param(int) AS SELECT count(*) FROM pax_test.vec_exec WHERE id < $1;
EXPLAIN (COSTS OFF) EXECUTE vec_param(10);
EXECUTE vec_param(10);

SET optimizer = on;
EXPLAIN (COSTS OFF) SELECT count(*) FROM pax_test.vec_exec;
EXPLAIN (VERBOSE, COSTS OFF) SELECT count(*) FROM pax_test.vec_exec;
SELECT count(*) FROM pax_test.vec_exec;
EXPLAIN (COSTS OFF) SELECT id, string_value, day FROM pax_test.vec_exec
WHERE id % 10 = 0 ORDER BY id;
SELECT id, string_value, day FROM pax_test.vec_exec
WHERE id % 10 = 0 ORDER BY id;
SELECT count(*) FROM pax_test.vec_exec WHERE string_value = 'absent';
EXPLAIN (COSTS OFF) SELECT count(*) FROM pax_test.vec_exec WHERE char_value = 'x';
SELECT count(*) FROM pax_test.vec_exec WHERE char_value = 'x';
SELECT min(length(char_value)), max(length(char_value)) FROM pax_test.vec_exec;
SELECT char_value, count(*) FROM pax_test.vec_exec GROUP BY char_value
ORDER BY char_value LIMIT 2;
SELECT count(DISTINCT char_value) FROM pax_test.vec_exec;
EXPLAIN (COSTS OFF)
SELECT count(DISTINCT flag), count(DISTINCT small_value),
       count(DISTINCT large_value), count(DISTINCT string_value)
FROM pax_test.vec_exec;
SELECT count(DISTINCT flag), count(DISTINCT small_value),
       count(DISTINCT large_value), count(DISTINCT string_value)
FROM pax_test.vec_exec;
EXPLAIN (COSTS OFF) SELECT char_value FROM pax_test.vec_exec
ORDER BY char_value LIMIT 2;
SELECT char_value FROM pax_test.vec_exec ORDER BY char_value LIMIT 2;

SET optimizer = off;
DELETE FROM pax_test.vec_exec WHERE id % 10 = 0;
DELETE FROM pax_test.vec_exec WHERE id <= 128;
SELECT count(*) FROM pax_test.vec_exec;
SELECT id, string_value FROM pax_test.vec_exec WHERE id % 25 = 0 ORDER BY id;

ALTER TABLE pax_test.vec_exec ADD added_value text DEFAULT 'default';
ALTER TABLE pax_test.vec_exec ADD added_date date DEFAULT '2000-01-01';
ALTER TABLE pax_test.vec_exec ADD added_ts timestamp DEFAULT '2000-01-01 00:00:00';
ALTER TABLE pax_test.vec_exec ADD added_tstz timestamptz DEFAULT '2000-01-01 00:00:00+00';
ALTER TABLE pax_test.vec_exec ADD added_char char(4) DEFAULT 'xy';
ALTER TABLE pax_test.vec_exec ADD added_infinite_date date DEFAULT 'infinity';
ALTER TABLE pax_test.vec_exec ADD added_infinite_ts timestamp DEFAULT '-infinity';
SELECT id, added_value, added_date, added_ts, added_tstz, added_char,
       octet_length(added_char) AS default_char_bytes,
       added_infinite_date, added_infinite_ts
FROM pax_test.vec_exec WHERE id = 129;
ALTER TABLE pax_test.vec_exec DROP COLUMN numeric_value;
ALTER TABLE pax_test.vec_exec ADD numeric_value numeric DEFAULT 1.25;
SELECT id, numeric_value FROM pax_test.vec_exec WHERE id = 129;

INSERT INTO pax_test.vec_exec (id) VALUES (101);
SELECT id, added_value, added_date, added_ts, added_tstz, added_char,
       added_infinite_date, added_infinite_ts
FROM pax_test.vec_exec WHERE id = 101;

SELECT id, 1 / (id - id) FROM pax_test.vec_exec WHERE id = 129;
SELECT count(*) FROM pax_test.vec_exec;

CREATE TABLE pax_test.vec_exec_partitioned (id int4, value text)
USING pax PARTITION BY RANGE (id);
CREATE TABLE pax_test.vec_exec_partitioned_1 PARTITION OF pax_test.vec_exec_partitioned
FOR VALUES FROM (0) TO (100);
CREATE TABLE pax_test.vec_exec_partitioned_2 PARTITION OF pax_test.vec_exec_partitioned
FOR VALUES FROM (100) TO (200);
INSERT INTO pax_test.vec_exec_partitioned SELECT i, 'v' || i FROM generate_series(1, 150) i;
EXPLAIN (COSTS OFF) SELECT count(*) FROM pax_test.vec_exec_partitioned;
SELECT count(*) FROM pax_test.vec_exec_partitioned;
SET optimizer = on;
EXPLAIN (COSTS OFF) SELECT count(*) FROM pax_test.vec_exec_partitioned;
SELECT count(*) FROM pax_test.vec_exec_partitioned;
SET optimizer = off;

SET vec_exec.mode = off;
CREATE TEMP TABLE vec_stock AS
SELECT id, small_value, flag, ratio, day, ts, tstz, string_value,
       varchar_value, char_value, added_value, added_date, added_ts,
       added_tstz, added_char, added_infinite_date, added_infinite_ts
FROM pax_test.vec_exec;
SET vec_exec.mode = on;
EXPLAIN (COSTS OFF) CREATE TEMP TABLE vec_vector AS
SELECT id, small_value, flag, ratio, day, ts, tstz, string_value,
       varchar_value, char_value, added_value, added_date, added_ts,
       added_tstz, added_char, added_infinite_date, added_infinite_ts
FROM pax_test.vec_exec;
CREATE TEMP TABLE vec_vector AS
SELECT id, small_value, flag, ratio, day, ts, tstz, string_value,
       varchar_value, char_value, added_value, added_date, added_ts,
       added_tstz, added_char, added_infinite_date, added_infinite_ts
FROM pax_test.vec_exec;
SELECT count(*) AS stock_only FROM (
  SELECT * FROM vec_stock EXCEPT ALL SELECT * FROM vec_vector
) difference;
SELECT count(*) AS vector_only FROM (
  SELECT * FROM vec_vector EXCEPT ALL SELECT * FROM vec_stock
) difference;

CREATE TABLE pax_test.vec_exec_empty (id int4, value text)
USING pax DISTRIBUTED BY (id);
SELECT count(*) FROM pax_test.vec_exec_empty;
SELECT count(value) FROM pax_test.vec_exec_empty;

CREATE TABLE pax_test.vec_exec_volatile_source (id int4)
USING pax DISTRIBUTED BY (id);
INSERT INTO pax_test.vec_exec_volatile_source SELECT i FROM generate_series(1, 10) i;
CREATE SEQUENCE pax_test.vec_exec_volatile_seq;
SET optimizer = off;
SET vec_exec.mode = off;
SELECT count(*) FROM (
  SELECT nextval('pax_test.vec_exec_volatile_seq')
  FROM pax_test.vec_exec_volatile_source
) volatile_source;
CREATE TEMP TABLE vec_volatile_stock_state AS
SELECT last_value, is_called FROM pax_test.vec_exec_volatile_seq;
SELECT is_called AS stock_evaluated FROM vec_volatile_stock_state;
SET vec_exec.mode = on;
EXPLAIN (COSTS OFF) SELECT count(*) FROM (
  SELECT nextval('pax_test.vec_exec_volatile_seq')
  FROM pax_test.vec_exec_volatile_source
) volatile_source;
SELECT count(*) FROM (
  SELECT nextval('pax_test.vec_exec_volatile_seq')
  FROM pax_test.vec_exec_volatile_source
) volatile_source;
SELECT current_state.is_called AND
       current_state.last_value = stock_state.last_value AS volatile_preserved
FROM pax_test.vec_exec_volatile_seq current_state,
     vec_volatile_stock_state stock_state;

CREATE ROLE pax_vec_rls_role NOSUPERUSER;
GRANT USAGE ON SCHEMA pax_test TO pax_vec_rls_role;
GRANT SELECT ON pax_test.vec_exec TO pax_vec_rls_role;
ALTER TABLE pax_test.vec_exec ENABLE ROW LEVEL SECURITY;
CREATE POLICY vec_exec_rls_policy ON pax_test.vec_exec FOR SELECT
TO pax_vec_rls_role USING (id = 129);
SET ROLE pax_vec_rls_role;
EXPLAIN (COSTS OFF) SELECT id FROM pax_test.vec_exec;
EXPLAIN (COSTS OFF) SELECT id FROM (
  SELECT id FROM pax_test.vec_exec OFFSET 0
) nested_security;
SELECT id FROM (
  SELECT id FROM pax_test.vec_exec OFFSET 0
) nested_security ORDER BY id;
SET optimizer = on;
EXPLAIN (COSTS OFF) SELECT id FROM (
  SELECT id FROM pax_test.vec_exec OFFSET 0
) nested_security;
SELECT id FROM (
  SELECT id FROM pax_test.vec_exec OFFSET 0
) nested_security ORDER BY id;
RESET ROLE;
DROP TABLE pax_test.vec_exec_volatile_source;
DROP SEQUENCE pax_test.vec_exec_volatile_seq;
DROP TABLE vec_volatile_stock_state;

SET optimizer = off;
SET vec_exec.mode = off;
SELECT count(*) FROM pax_test.vec_exec;
DROP TABLE pax_test.vec_exec;
DROP TABLE pax_test.vec_exec_empty;
REVOKE USAGE ON SCHEMA pax_test FROM pax_vec_rls_role;
DROP ROLE pax_vec_rls_role;
RESET timezone;
