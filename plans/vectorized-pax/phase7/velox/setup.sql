SET client_min_messages=WARNING;
DROP TABLE IF EXISTS vec_velox_cases;
CREATE TABLE vec_velox_cases (
  id integer,
  small smallint,
  big bigint,
  d date,
  txt text
) USING pax DISTRIBUTED BY (id);
INSERT INTO vec_velox_cases VALUES
  (1, 1, 100, DATE '2020-01-01', 'a'),
  (2, -2, -200, DATE '2020-01-02', NULL),
  (3, NULL, 300, NULL, 'c'),
  (4, 4, NULL, DATE '2019-12-31', NULL),
  (NULL, 8, 800, DATE '2020-01-03', 'e');
ANALYZE vec_velox_cases;
