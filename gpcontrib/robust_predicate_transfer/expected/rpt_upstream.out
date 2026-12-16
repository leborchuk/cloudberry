---------------------------------------------------------------------------
--
-- Licensed to the Apache Software Foundation (ASF) under one
-- or more contributor license agreements.  See the NOTICE file
-- distributed with this work for additional information
-- regarding copyright ownership.  The ASF licenses this file
-- to you under the Apache License, Version 2.0 (the
-- "License"); you may not use this file except in compliance
-- with the License.  You may obtain a copy of the License at
--
--  http://www.apache.org/licenses/LICENSE-2.0
--
-- Unless required by applicable law or agreed to in writing,
-- software distributed under the License is distributed on an
-- "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
-- KIND, either express or implied.  See the License for the
-- specific language governing permissions and limitations
-- under the License.
--
---------------------------------------------------------------------------
CREATE EXTENSION robust_predicate_transfer;
SET anser.runtime_filter = off;
SET rpt.enable = on;
SET rpt.forward = on;
SET rpt.backward = on;
SET rpt.prefer_inplace = off;
SET rpt.key_survival = off;
SET rpt.forward_total_cost = off;
SET rpt.forward_min_root_rows = 0;
SET rpt.forward_max_selectivity = 1;
SET rpt.forward_max_exchange_ms = -1;
SET anser.timeout_ms = 600000;
SET statement_timeout = '10s';
SET work_mem = '4MB';
CREATE TABLE rpt_up_fact (k int, other int, v int) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_dim (k int, marker int, keep boolean) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_none (k int, keep boolean) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_null (k int, keep boolean) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_empty_root (k int, v int) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_local_root (k int, v int) DISTRIBUTED BY (k);
CREATE TABLE rpt_up_local_dim (k int, s int) DISTRIBUTED BY (s);
CREATE TABLE rpt_up_local_sub (k int, keep boolean) DISTRIBUTED BY (k);
CREATE TABLE rpt_up_outer (k int, v int) DISTRIBUTED BY (k);
CREATE TABLE rpt_up_build (k int, v int) DISTRIBUTED BY (k);
CREATE TABLE rpt_up_x (k int, v int) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_y (k int, v int, keep boolean) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_z (k int, v int, keep boolean) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_cart_a (v int) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_cart_b (v int) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_up_part (k int, v int) DISTRIBUTED RANDOMLY
    PARTITION BY RANGE (k) (START (0) END (20) EVERY (10));
INSERT INTO rpt_up_fact
    SELECT CASE WHEN i % 97 = 0 THEN NULL ELSE i % 100 END,
           i % 100, i FROM generate_series(1, 20000) i;
INSERT INTO rpt_up_dim
    SELECT i, i, i % 2 = 0 FROM generate_series(0, 99) i;
INSERT INTO rpt_up_dim VALUES (NULL, -1, true), (NULL, -1, true);
INSERT INTO rpt_up_null SELECT NULL, true FROM generate_series(1, 5);
INSERT INTO rpt_up_empty_root SELECT i, i FROM generate_series(1, 20000) i;
INSERT INTO rpt_up_local_root SELECT i % 100, i FROM generate_series(1, 10000) i;
INSERT INTO rpt_up_local_dim SELECT i, i % 10 FROM generate_series(0, 99) i;
INSERT INTO rpt_up_local_sub SELECT i, i < 3 FROM generate_series(0, 9) i;
INSERT INTO rpt_up_outer SELECT i % 100, i FROM generate_series(1, 10000) i;
INSERT INTO rpt_up_build SELECT i % 100, i FROM generate_series(1, 20000) i;
INSERT INTO rpt_up_x
    SELECT CASE WHEN i % 5 = 0 THEN NULL ELSE i % 8 END, i
    FROM generate_series(1, 40) i;
INSERT INTO rpt_up_y
    SELECT CASE WHEN i % 4 = 0 THEN NULL ELSE i % 8 END, i, i % 3 = 0
    FROM generate_series(1, 24) i;
INSERT INTO rpt_up_z
    SELECT CASE WHEN i % 6 = 0 THEN NULL ELSE i % 8 END, i, i % 2 = 0
    FROM generate_series(1, 16) i;
INSERT INTO rpt_up_cart_a VALUES (1), (2);
INSERT INTO rpt_up_cart_b VALUES (3), (4), (5);
INSERT INTO rpt_up_part SELECT i, i FROM generate_series(0, 19) i;
ANALYZE rpt_up_fact;
ANALYZE rpt_up_dim;
ANALYZE rpt_up_none;
ANALYZE rpt_up_null;
ANALYZE rpt_up_empty_root;
ANALYZE rpt_up_local_root;
ANALYZE rpt_up_local_dim;
ANALYZE rpt_up_local_sub;
ANALYZE rpt_up_outer;
ANALYZE rpt_up_build;
ANALYZE rpt_up_x;
ANALYZE rpt_up_y;
ANALYZE rpt_up_z;
ANALYZE rpt_up_cart_a;
ANALYZE rpt_up_cart_b;
ANALYZE rpt_up_part;
-- Keep the optimizer's nonempty estimate while execution sees an empty root.
DELETE FROM rpt_up_empty_root;
DELETE FROM rpt_up_local_dim;
DELETE FROM rpt_up_outer;
INSERT INTO rpt_up_outer VALUES (0, 0);
CREATE FUNCTION pg_temp.rpt_up_run(q text, enabled boolean)
RETURNS SETOF text LANGUAGE plpgsql AS $$
BEGIN
    PERFORM set_config('rpt.enable', CASE WHEN enabled THEN 'on' ELSE 'off' END, true);
    RETURN QUERY EXECUTE format('SELECT to_jsonb(t)::text FROM (%s) t', q);
    PERFORM set_config('rpt.enable', 'on', true);
END
$$;
CREATE FUNCTION pg_temp.rpt_up_assert_equal(q text, label text)
RETURNS void LANGUAGE plpgsql AS $$
DECLARE
    equal boolean;
BEGIN
    EXECUTE 'SELECT NOT EXISTS (
                    (SELECT * FROM pg_temp.rpt_up_run($1, true))
                    EXCEPT ALL
                    (SELECT * FROM pg_temp.rpt_up_run($1, false))) AND
                NOT EXISTS (
                    (SELECT * FROM pg_temp.rpt_up_run($1, false))
                    EXCEPT ALL
                    (SELECT * FROM pg_temp.rpt_up_run($1, true)))'
        INTO equal USING q;
    IF NOT equal THEN
        RAISE EXCEPTION 'result mismatch: % (optimizer=%): %',
            label, current_setting('optimizer'), q;
    END IF;
END
$$;
CREATE FUNCTION pg_temp.rpt_up_plan(q text, do_analyze boolean)
RETURNS jsonb LANGUAGE plpgsql AS $$
DECLARE
    plan jsonb;
BEGIN
    EXECUTE format('EXPLAIN (%s VERBOSE, FORMAT JSON) %s',
                   CASE WHEN do_analyze THEN 'ANALYZE,' ELSE '' END, q) INTO plan;
    RETURN plan;
END
$$;
CREATE FUNCTION pg_temp.rpt_up_nodes(plan jsonb, in_reducer boolean)
RETURNS SETOF jsonb LANGUAGE sql AS $$
    WITH RECURSIVE walk(node, in_init) AS (
        SELECT plan->0->'Plan', false
        UNION ALL
        SELECT child, in_init OR coalesce(child->>'Parent Relationship', '') = 'InitPlan'
        FROM walk CROSS JOIN LATERAL jsonb_array_elements(coalesce(node->'Plans', '[]')) child
    )
    SELECT node FROM walk WHERE in_init = in_reducer
$$;
DO $$
DECLARE
    opt text;
    q text;
    label text;
    dump text;
    plan jsonb;
    cartesian constant text :=
        'SELECT count(*), sum(f.v * a.v * b.v)
           FROM rpt_up_fact f JOIN rpt_up_dim d ON f.k = d.k
           CROSS JOIN rpt_up_cart_a a CROSS JOIN rpt_up_cart_b b
          WHERE d.keep';
    local_empty constant text :=
        'SELECT count(*), sum(f.v) FROM rpt_up_fact f
           JOIN rpt_up_local_dim d ON f.k = d.k
           JOIN rpt_up_local_sub u ON d.s = u.k WHERE u.keep';
BEGIN
    FOREACH opt IN ARRAY ARRAY['off', 'on'] LOOP
        PERFORM set_config('optimizer', opt, true);
        FOR label, q IN
            SELECT * FROM (VALUES
                ('empty forward producer',
                 'SELECT f.k, f.v FROM rpt_up_fact f JOIN rpt_up_none n ON f.k = n.k WHERE n.keep'),
                ('empty forward consumer',
                 'SELECT f.k, f.v FROM rpt_up_empty_root f JOIN rpt_up_dim d ON f.k = d.k WHERE d.keep'),
                ('empty downstream hash input',
                 'SELECT f.k, count(*) FROM rpt_up_fact f JOIN rpt_up_dim d ON f.k = d.k
                    JOIN rpt_up_none n ON f.other = n.k WHERE d.keep AND n.keep GROUP BY f.k'),
                ('NULL-only equality build',
                 'SELECT f.k, f.v FROM rpt_up_fact f JOIN rpt_up_null n ON f.k = n.k WHERE n.keep'),
                ('NULL-only null-safe build',
                 'SELECT f.k, f.v FROM rpt_up_fact f JOIN rpt_up_null n ON f.k IS NOT DISTINCT FROM n.k WHERE n.keep'),
                ('ordinary equality across null-safe join',
                 'SELECT j.k, d.marker FROM (SELECT f.k, f.v FROM rpt_up_fact f JOIN rpt_up_null n
                    ON f.k IS NOT DISTINCT FROM n.k) j JOIN rpt_up_dim d ON j.k = d.k WHERE d.keep'),
                ('empty local reducer hop', local_empty),
                ('empty co-located outer on some segments',
                 'SELECT o.k, sum(o.v), sum(b.v) FROM rpt_up_outer o
                    JOIN rpt_up_build b ON o.k = b.k GROUP BY o.k'),
                ('outer join transitivity',
                 'SELECT x.k, x.v, y.v, z.v FROM rpt_up_x x LEFT JOIN rpt_up_y y
                    ON x.k = y.k AND y.keep JOIN rpt_up_z z ON x.k = z.k WHERE z.keep'),
                ('less-than join key tracing',
                 'SELECT x.k, count(y.v), sum(z.v) FROM rpt_up_x x JOIN rpt_up_y y
                    ON x.k < y.k JOIN rpt_up_z z ON x.k = z.k WHERE z.keep GROUP BY x.k'),
                ('not-equal join key tracing',
                 'SELECT x.k, count(y.v), sum(z.v) FROM rpt_up_x x JOIN rpt_up_y y
                    ON x.k <> y.k JOIN rpt_up_z z ON x.k = z.k WHERE z.keep GROUP BY x.k'),
                ('one Cartesian input',
                 'SELECT count(*), sum(f.v * a.v) FROM rpt_up_fact f
                    JOIN rpt_up_dim d ON f.k = d.k CROSS JOIN rpt_up_cart_a a WHERE d.keep'),
                ('two Cartesian inputs', cartesian),
                ('one-time false Result',
                 'SELECT f.k, d.marker FROM rpt_up_fact f JOIN rpt_up_dim d ON f.k = d.k
                    JOIN (SELECT k FROM rpt_up_dim WHERE false OFFSET 0) e ON e.k = f.other
                   WHERE d.keep'),
                ('statically pruned Append',
                 'SELECT f.k, d.marker FROM rpt_up_fact f JOIN rpt_up_dim d ON f.k = d.k
                    JOIN rpt_up_part p ON p.k = f.other WHERE d.keep AND p.k = -1')
            ) AS cases(label, query)
        LOOP
            PERFORM pg_temp.rpt_up_assert_equal(q, label);
        END LOOP;

        dump := rpt_transfer_plan(local_empty);
        IF dump NOT LIKE '%in-process%' THEN
            RAISE EXCEPTION 'empty local hop was not exercised (optimizer=%): %', opt, dump;
        END IF;
        plan := pg_temp.rpt_up_plan(cartesian, true);
        IF coalesce((SELECT max((n->>'Actual Rows')::float8)
                       FROM pg_temp.rpt_up_nodes(plan, true) n
                      WHERE n->>'Custom Plan Provider' = 'Anser Bloom Producer'), 0) > 102 THEN
            RAISE EXCEPTION 'Cartesian input multiplied a Bloom build (optimizer=%): %', opt, plan;
        END IF;
        IF opt = 'on' THEN
            dump := rpt_transfer_plan(
                'SELECT f.k FROM rpt_up_fact f JOIN rpt_up_null n
                   ON f.k IS NOT DISTINCT FROM n.k WHERE n.keep');
            IF dump !~ 'vertex [0-9]+ n rows=' OR dump !~ 'vertex [0-9]+ f rows=' THEN
                RAISE EXCEPTION 'GPORCA null-safe hash join produced no transfer edge: %', dump;
            END IF;
        END IF;
    END LOOP;
END
$$;
DO $$
DECLARE
    opt text;
    q constant text := 'SELECT r.k, r.v FROM rpt_up_local_root r
        JOIN rpt_up_local_sub b ON r.k = b.k WHERE b.k + 0 < 0';
BEGIN
    PERFORM set_config('rpt.forward', 'off', true);
    PERFORM set_config('rpt.prefer_inplace', 'on', true);
    PERFORM set_config('anser.runtime_filter_inplace', 'on', true);
    PERFORM set_config('gp_enable_runtime_filter_pushdown', 'off', true);
    FOREACH opt IN ARRAY ARRAY['off', 'on'] LOOP
        PERFORM set_config('optimizer', opt, true);
        PERFORM pg_temp.rpt_up_assert_equal(q, 'empty in-place build');
    END LOOP;
END
$$;
DROP TABLE rpt_up_fact, rpt_up_dim, rpt_up_none, rpt_up_null, rpt_up_empty_root,
           rpt_up_local_root, rpt_up_local_dim, rpt_up_local_sub,
           rpt_up_outer, rpt_up_build, rpt_up_x, rpt_up_y, rpt_up_z, rpt_up_cart_a, rpt_up_cart_b, rpt_up_part;
DROP EXTENSION robust_predicate_transfer;
RESET anser.runtime_filter;
RESET rpt.enable;
RESET rpt.forward;
RESET rpt.backward;
RESET rpt.prefer_inplace;
RESET rpt.key_survival;
RESET rpt.forward_total_cost;
RESET rpt.forward_min_root_rows;
RESET rpt.forward_max_selectivity;
RESET rpt.forward_max_exchange_ms;
RESET anser.timeout_ms;
RESET statement_timeout;
RESET work_mem;
RESET anser.runtime_filter_inplace;
RESET gp_enable_runtime_filter_pushdown;
