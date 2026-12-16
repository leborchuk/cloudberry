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
SET rpt.backward = off;
SET rpt.prefer_inplace = off;
SET rpt.key_survival = off;
SET rpt.forward_total_cost = off;
SET rpt.forward_min_root_rows = 0;
SET rpt.forward_max_selectivity = 1;
SET rpt.forward_max_exchange_ms = -1;
SET anser.timeout_ms = 600000;
SET statement_timeout = '30s';
CREATE TABLE rpt_cte_day (day_key int, week_key int, month_key int) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_cte_sale (store_key int, day_key int, amount int) DISTRIBUTED RANDOMLY;
CREATE TABLE rpt_cte_store (store_key int, keep boolean) DISTRIBUTED RANDOMLY;
INSERT INTO rpt_cte_day
    SELECT i, i / 7, i / 70 FROM generate_series(0, 999) i;
INSERT INTO rpt_cte_sale
    SELECT i % 20, i % 1000, i FROM generate_series(1, 100000) i;
INSERT INTO rpt_cte_store SELECT i, i % 2 = 0 FROM generate_series(0, 19) i;
ANALYZE rpt_cte_day;
ANALYZE rpt_cte_sale;
ANALYZE rpt_cte_store;
CREATE SEQUENCE rpt_cte_eval_seq;
CREATE FUNCTION pg_temp.rpt_cte_run(q text, enabled boolean)
RETURNS SETOF text LANGUAGE plpgsql AS $$
BEGIN
    PERFORM set_config('rpt.enable', CASE WHEN enabled THEN 'on' ELSE 'off' END, true);
    RETURN QUERY EXECUTE format('SELECT to_jsonb(t)::text FROM (%s) t', q);
    PERFORM set_config('rpt.enable', 'on', true);
END
$$;
CREATE FUNCTION pg_temp.rpt_cte_run_raw(q text, enabled boolean)
RETURNS SETOF text LANGUAGE plpgsql AS $$
BEGIN
    PERFORM set_config('rpt.enable', CASE WHEN enabled THEN 'on' ELSE 'off' END, true);
    RETURN QUERY EXECUTE q;
    PERFORM set_config('rpt.enable', 'on', true);
END
$$;
CREATE FUNCTION pg_temp.rpt_cte_assert_equal_raw(q text, label text)
RETURNS void LANGUAGE plpgsql AS $$
DECLARE
    equal boolean;
BEGIN
    EXECUTE 'SELECT NOT EXISTS (
                    (SELECT * FROM pg_temp.rpt_cte_run_raw($1, true))
                    EXCEPT ALL
                    (SELECT * FROM pg_temp.rpt_cte_run_raw($1, false))) AND
                NOT EXISTS (
                    (SELECT * FROM pg_temp.rpt_cte_run_raw($1, false))
                    EXCEPT ALL
                    (SELECT * FROM pg_temp.rpt_cte_run_raw($1, true)))'
        INTO equal USING q;
    IF NOT equal THEN
        RAISE EXCEPTION 'result mismatch: % (optimizer=%)', label, current_setting('optimizer');
    END IF;
END
$$;
CREATE FUNCTION pg_temp.rpt_cte_assert_equal(q text, label text)
RETURNS void LANGUAGE plpgsql AS $$
DECLARE
    equal boolean;
BEGIN
    EXECUTE 'SELECT NOT EXISTS (
                    (SELECT * FROM pg_temp.rpt_cte_run($1, true))
                    EXCEPT ALL
                    (SELECT * FROM pg_temp.rpt_cte_run($1, false))) AND
                NOT EXISTS (
                    (SELECT * FROM pg_temp.rpt_cte_run($1, false))
                    EXCEPT ALL
                    (SELECT * FROM pg_temp.rpt_cte_run($1, true)))'
        INTO equal USING q;
    IF NOT equal THEN
        RAISE EXCEPTION 'result mismatch: % (optimizer=%): %',
            label, current_setting('optimizer'), q;
    END IF;
END
$$;
CREATE FUNCTION pg_temp.rpt_cte_plan(q text, do_analyze boolean)
RETURNS jsonb LANGUAGE plpgsql AS $$
DECLARE
    plan jsonb;
BEGIN
    EXECUTE format('EXPLAIN (%s VERBOSE, FORMAT JSON) %s',
                   CASE WHEN do_analyze THEN 'ANALYZE,' ELSE '' END, q) INTO plan;
    RETURN plan;
END
$$;
CREATE FUNCTION pg_temp.rpt_cte_nodes(plan jsonb)
RETURNS SETOF jsonb LANGUAGE sql AS $$
    WITH RECURSIVE walk(node) AS (
        SELECT plan->0->'Plan'
        UNION ALL
        SELECT child FROM walk CROSS JOIN LATERAL
            jsonb_array_elements(coalesce(node->'Plans', '[]')) child
    ) SELECT node FROM walk
$$;
DO $$
DECLARE
    opt text;
    dump text;
    plan jsonb;
    q constant text := $query$
        WITH weekly AS (
            SELECT d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.week_key, s.store_key)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total)
          FROM weekly y
          JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
          JOIN weekly x ON y.week_key = x.week_key - 20
          JOIN rpt_cte_day dx ON x.week_key = dx.week_key
           AND dx.month_key BETWEEN 2 AND 3
         GROUP BY y.week_key, y.store_key
    $query$;
    unfiltered constant text := $query$
        WITH weekly AS (
            SELECT d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.week_key, s.store_key)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total)
          FROM weekly y
          JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
          JOIN weekly x ON y.week_key = x.week_key - 20
          JOIN rpt_cte_day dx ON x.week_key = dx.week_key
         GROUP BY y.week_key, y.store_key
    $query$;
    merged_keys constant text := $query$
        WITH weekly AS (
            SELECT d.day_key, d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.day_key, d.week_key, s.store_key)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total)
          FROM weekly y
          JOIN rpt_cte_day d ON y.week_key = d.week_key
          JOIN weekly x ON x.day_key = d.day_key AND y.week_key = x.week_key - 20
         WHERE d.month_key BETWEEN 0 AND 3
         GROUP BY y.week_key, y.store_key
    $query$;
    unresolved constant text := $query$
        WITH weekly AS (
            SELECT d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.week_key, s.store_key)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total)
          FROM weekly y
          JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
          JOIN weekly x ON y.week_key = x.week_key - 20
          JOIN rpt_cte_day dx ON x.week_key = dx.week_key
           AND dx.month_key BETWEEN 2 AND 3
          CROSS JOIN (SELECT count(*) AS consumers FROM weekly z) z
         GROUP BY y.week_key, y.store_key
    $query$;
    different_keys constant text := $query$
        WITH weekly AS (
            SELECT d.week_key, st.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s
              JOIN rpt_cte_day d ON d.day_key = s.day_key
              JOIN rpt_cte_store st ON st.store_key = s.store_key
             GROUP BY d.week_key, st.store_key)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total)
          FROM weekly y
          JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
          JOIN weekly x ON y.week_key = x.week_key - 20
          JOIN rpt_cte_store sx ON x.store_key = sx.store_key AND sx.keep
         GROUP BY y.week_key, y.store_key
    $query$;
    joined_ctes constant text := $query$
        WITH a AS (
            SELECT d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.week_key, s.store_key),
        b AS (
            SELECT s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_store st ON st.store_key = s.store_key
             GROUP BY s.store_key)
        SELECT a.week_key, a.store_key, sum(a.total), sum(b.total)
          FROM a JOIN b ON a.store_key = b.store_key
          JOIN rpt_cte_day d ON a.week_key = d.week_key AND d.month_key BETWEEN 0 AND 1
         GROUP BY a.week_key, a.store_key
    $query$;
    single_ref constant text := $query$
        WITH weekly AS (
            SELECT d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.week_key, s.store_key)
        SELECT y.week_key, y.store_key, sum(y.total)
          FROM weekly y JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
         GROUP BY y.week_key, y.store_key
    $query$;
BEGIN
    FOREACH opt IN ARRAY ARRAY['off', 'on'] LOOP
        PERFORM set_config('optimizer', opt, true);
        PERFORM pg_temp.rpt_cte_assert_equal(q, 'disjoint shared-consumer windows');
        PERFORM pg_temp.rpt_cte_assert_equal(unfiltered, 'one unfiltered consumer');
        PERFORM pg_temp.rpt_cte_assert_equal(merged_keys, 'merged edge with different key coverage');
        PERFORM pg_temp.rpt_cte_assert_equal(unresolved, 'consumer without a resolvable equijoin');
        PERFORM pg_temp.rpt_cte_assert_equal(different_keys, 'different shared-consumer join keys');
        PERFORM pg_temp.rpt_cte_assert_equal(joined_ctes, 'CTE joined to another CTE');
        PERFORM pg_temp.rpt_cte_assert_equal(single_ref, 'single-reference CTE');
        IF opt = 'on' THEN
            dump := rpt_transfer_plan(q);
            IF dump NOT LIKE '%shared union%' OR
               (SELECT count(*) FROM regexp_split_to_table(dump, chr(10)) line
                WHERE line LIKE 'forward union producer%') <> 2 THEN
                RAISE EXCEPTION 'shared union was not selected: %', dump;
            END IF;
            plan := pg_temp.rpt_cte_plan(q, true);
            IF NOT EXISTS (SELECT FROM pg_temp.rpt_cte_nodes(plan) n
                           WHERE n->>'Node Type' = 'Shared Scan') OR
               NOT EXISTS (SELECT FROM pg_temp.rpt_cte_nodes(plan) n
                           WHERE n->>'Relation Name' = 'rpt_cte_sale'
                             AND (coalesce((n->>'Rows Removed by Bloom Filter')::float8, 0) +
                                  coalesce((n->>'Rows Removed by Pushdown Runtime Filter')::float8, 0)) > 0) OR
               NOT EXISTS (SELECT FROM pg_temp.rpt_cte_nodes(plan) n
                           WHERE n->>'Relation Name' = 'rpt_cte_day'
                             AND coalesce((n->>'Actual Rows')::float8, 0) < 1000) THEN
                RAISE EXCEPTION 'union filter did not reduce the shared producer inputs: %', plan;
            END IF;
            dump := rpt_transfer_plan(different_keys);
            IF dump LIKE '%decision=inject%' OR
               dump NOT LIKE '%decision=shared producer has a consumer without a forward filter%' THEN
                RAISE EXCEPTION 'different-key consumer coverage was not refused: %', dump;
            END IF;
            dump := rpt_transfer_plan(unfiltered);
            IF dump LIKE '%decision=inject%' OR
               dump NOT LIKE '%shared producer has a consumer without a forward filter%' THEN
                RAISE EXCEPTION 'unfiltered consumer did not disable the union: %', dump;
            END IF;
            dump := rpt_transfer_plan(merged_keys);
            IF dump LIKE '%decision=inject%' OR
               dump NOT LIKE '%shared producer has a consumer without a forward filter%' THEN
                RAISE EXCEPTION 'merged edge claimed coverage from another key: %', dump;
            END IF;
            dump := rpt_transfer_plan(unresolved);
            IF dump LIKE '%decision=inject%' OR
               dump NOT LIKE '%shared producer has a consumer without a forward filter%' THEN
                RAISE EXCEPTION 'unresolved consumer did not disable the union: %', dump;
            END IF;
        END IF;
    END LOOP;
END
$$;
DO $$
DECLARE
    opt text;
    grouping text;
    dump text;
    plan jsonb;
    volatile_query text;
    grouped constant text := $query$
        WITH weekly AS (
            SELECT d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY %s)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total)
          FROM weekly y
          JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
          JOIN weekly x ON y.week_key = x.week_key - 20
          JOIN rpt_cte_day dx ON x.week_key = dx.week_key
           AND dx.month_key BETWEEN 2 AND 3
         GROUP BY y.week_key, y.store_key
    $query$;
    aggregate_key constant text := $query$
        WITH weekly AS (
            SELECT s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s GROUP BY s.store_key)
        SELECT y.store_key, sum(y.total), sum(x.total)
          FROM weekly y JOIN weekly x ON y.store_key = x.store_key
          JOIN rpt_cte_day dy ON y.total = dy.week_key AND dy.month_key BETWEEN 0 AND 1
          JOIN rpt_cte_day dx ON x.total = dx.week_key AND dx.month_key BETWEEN 2 AND 3
         GROUP BY y.store_key
    $query$;
    expression_key constant text := $query$
        WITH weekly AS (
            SELECT d.week_key + 0 AS week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.week_key + 0, s.store_key)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total)
          FROM weekly y
          JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
          JOIN weekly x ON y.week_key = x.week_key - 20
          JOIN rpt_cte_day dx ON x.week_key = dx.week_key
           AND dx.month_key BETWEEN 2 AND 3
         GROUP BY y.week_key, y.store_key
    $query$;
    recursive constant text :=
        'WITH RECURSIVE r(k) AS (VALUES (1) UNION ALL SELECT k + 1 FROM r WHERE k < 5) SELECT k FROM r';
    writable constant text :=
        'WITH changed AS (DELETE FROM rpt_cte_store WHERE false RETURNING store_key) SELECT to_jsonb(t)::text FROM changed t';
    volatile_cte constant text := $query$
        WITH v AS (
            SELECT d.day_key, d.week_key, 1 AS marker FROM rpt_cte_day d
             WHERE nextval('rpt_cte_eval_seq') > 0)
        SELECT y.week_key, count(*) FROM v y JOIN v x ON y.week_key = x.week_key
          JOIN rpt_cte_store s ON y.week_key = s.store_key AND s.keep
         GROUP BY y.week_key
    $query$;
    volatile_join constant text := $query$
        WITH v AS (
            SELECT d.day_key, d.week_key FROM rpt_cte_day d
              LEFT JOIN rpt_cte_store st ON d.week_key = st.store_key AND random() >= 0)
        SELECT y.week_key, count(*) FROM v y JOIN v x ON y.week_key = x.week_key
          JOIN rpt_cte_store s ON y.week_key = s.store_key AND s.keep
         GROUP BY y.week_key
    $query$;
    subplan_ref constant text := $query$
        WITH weekly AS (
            SELECT d.week_key, s.store_key, sum(s.amount) AS total
              FROM rpt_cte_sale s JOIN rpt_cte_day d ON d.day_key = s.day_key
             GROUP BY d.week_key, s.store_key)
        SELECT y.week_key, y.store_key, sum(y.total), sum(x.total),
               (SELECT nextval('rpt_cte_eval_seq') FROM weekly z WHERE z.week_key = y.week_key LIMIT 1) IS NOT NULL
          FROM weekly y
          JOIN rpt_cte_day dy ON y.week_key = dy.week_key
           AND dy.month_key BETWEEN 0 AND 1
          JOIN weekly x ON y.week_key = x.week_key - 20
          JOIN rpt_cte_day dx ON x.week_key = dx.week_key
           AND dx.month_key BETWEEN 2 AND 3
         GROUP BY y.week_key, y.store_key
    $query$;
BEGIN
    FOREACH opt IN ARRAY ARRAY['off', 'on'] LOOP
        PERFORM set_config('optimizer', opt, true);
        FOREACH grouping IN ARRAY ARRAY[
            'ROLLUP (d.week_key, s.store_key)',
            'CUBE (d.week_key, s.store_key)',
            'GROUPING SETS ((d.week_key, s.store_key), (d.week_key))'
        ] LOOP
            PERFORM pg_temp.rpt_cte_assert_equal(format(grouped, grouping), 'grouping refusal');
            IF opt = 'on' AND rpt_transfer_plan(format(grouped, grouping)) LIKE '%shared union%' THEN
                RAISE EXCEPTION 'unsafe grouping key reached a shared producer: %s', grouping;
            END IF;
        END LOOP;
        PERFORM pg_temp.rpt_cte_assert_equal(expression_key, 'expression group key');
        IF opt = 'on' AND rpt_transfer_plan(expression_key) LIKE '%shared union%' THEN
            RAISE EXCEPTION 'expression group key became a transfer key';
        END IF;
        PERFORM pg_temp.rpt_cte_assert_equal(aggregate_key, 'aggregate output join key');
        IF opt = 'on' AND rpt_transfer_plan(aggregate_key) LIKE '%shared union%' THEN
            RAISE EXCEPTION 'aggregate output became a transfer key';
        END IF;
        PERFORM pg_temp.rpt_cte_assert_equal(recursive, 'recursive CTE refusal');
        IF rpt_transfer_plan(recursive) NOT LIKE '%refusal: recursive CTE%' THEN
            RAISE EXCEPTION 'recursive CTE refusal is not explicit';
        END IF;
        PERFORM pg_temp.rpt_cte_assert_equal_raw(writable, 'writable CTE refusal');
        IF rpt_transfer_plan(writable) NOT LIKE '%refusal: writable CTE%' THEN
            RAISE EXCEPTION 'writable CTE refusal is not explicit';
        END IF;
        PERFORM pg_temp.rpt_cte_assert_equal(subplan_ref, 'Shared Scan consumer inside a SubPlan');
        IF opt = 'on' THEN
            plan := pg_temp.rpt_cte_plan(subplan_ref, false);
            IF NOT EXISTS (SELECT FROM pg_temp.rpt_cte_nodes(plan) n
                           WHERE n->>'Parent Relationship' IN ('SubPlan', 'InitPlan')) THEN
                RAISE EXCEPTION 'subplan fixture did not create a subplan: %', plan;
            END IF;
        END IF;
        IF opt = 'on' AND rpt_transfer_plan(subplan_ref) NOT LIKE
           '%refusal: Shared Scan consumer inside a SubPlan%' THEN
            RAISE EXCEPTION 'subplan consumer did not veto the shared producer: %',
                rpt_transfer_plan(subplan_ref);
        END IF;
        FOREACH volatile_query IN ARRAY ARRAY[volatile_cte, volatile_join] LOOP
            PERFORM pg_temp.rpt_cte_assert_equal(volatile_query, 'volatile CTE refusal');
            IF opt = 'on' THEN
                dump := rpt_transfer_plan(volatile_query);
                IF dump NOT LIKE '%refusal: volatile CTE expression%' THEN
                    RAISE EXCEPTION 'volatile CTE refusal is not explicit: %', dump;
                END IF;
                plan := pg_temp.rpt_cte_plan(volatile_query, true);
                IF NOT EXISTS (SELECT FROM pg_temp.rpt_cte_nodes(plan) n
                               WHERE n->>'Node Type' = 'Shared Scan') OR
                   EXISTS (SELECT FROM pg_temp.rpt_cte_nodes(plan) n
                           WHERE coalesce(n->>'Custom Plan Provider', '') LIKE '%Bloom%') THEN
                    RAISE EXCEPTION 'volatile producer received a Bloom filter: %', plan;
                END IF;
            END IF;
        END LOOP;
    END LOOP;
END
$$;
DROP TABLE rpt_cte_day, rpt_cte_sale, rpt_cte_store;
DROP SEQUENCE rpt_cte_eval_seq;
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
