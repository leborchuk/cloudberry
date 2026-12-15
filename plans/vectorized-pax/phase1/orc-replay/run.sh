#!/usr/bin/env bash
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
pg_config=${PG_CONFIG:-pg_config}
includes=$("$pg_config" --includedir)
server=$("$pg_config" --includedir-server)
lib=$("$pg_config" --pkglibdir)
bin=$("$pg_config" --bindir)
repeats=${REPEATS:-0}
pax_source=${PAX_SOURCE:-$(cd "$here/../../../.." && pwd)/contrib/pax_storage/src/cpp}

"${CXX:-c++}" -std=c++17 -O2 -g -fPIC -shared \
  -I"$server" -I"$includes" -I"$includes/pax" -I"$pax_source" \
  "$here/replay.cc" -L"$lib" -Wl,-rpath,"$lib" -l:pax.so \
  -o "$build/orc_replay.so"

run_case() {
  local name=$1 fixture=$2 natts=$3 user_index=$4 wide=$5 deletes=$6
  [[ -z ${CASE:-} || $CASE == "$name" ]] || return 0
  local output rows digest groups ns expected
  output=$("$bin/psql" -XAtq -v ON_ERROR_STOP=1 \
    -v module="$build/orc_replay.so" -v fixture="$here/$fixture" \
    -v natts="$natts" -v user_index="$user_index" -v wide="$wide" \
    -v deletes="$deletes" -v repeats="$repeats" <<'SQL'
CREATE FUNCTION pg_temp.orc_replay(text, int, int, bool, int, int)
RETURNS text AS :'module', 'orc_replay' LANGUAGE C STRICT;
SELECT pg_temp.orc_replay(:'fixture', :natts, :user_index, :wide, :deletes, :repeats);
SQL
  )
  read -r rows digest groups ns <<< "$output"
  expected=$(awk -v name="$name" '$1 == name {print $2, $3}' "$here/expected.txt")
  if [[ "$rows $digest" != "$expected" ]]; then
    printf '%s: expected %s, got %s\n' "$name" "$expected" "$output" >&2
    return 1
  fi
  printf '%s rows=%s digest=%s groups=%s' "$name" "$rows" "$digest" "$groups"
  if (( repeats > 0 && rows > 0 )); then
    awk -v ns="$ns" -v rows="$rows" -v repeats="$repeats" \
      'BEGIN {printf " scan_ns_per_row=%.2f", ns / rows / repeats}'
  fi
  printf '\n'
}

case ${CASE:-} in
  ""|hits-narrow|hits-wide|mixed-wide|mixed-deletes|mixed-long-deletes|mixed-all-deletes) ;;
  *) printf "Unknown CASE: %s\n" "$CASE" >&2; exit 2 ;;
esac

run_case hits-narrow hits-content0-block0.porc 105 9 false 0
run_case hits-wide hits-content0-block0.porc 105 9 true 0
run_case mixed-wide mixed-content1-block0.porc 3 1 true 0
run_case mixed-deletes mixed-content1-block0.porc 3 1 true 1
run_case mixed-long-deletes mixed-content1-block0.porc 3 1 true 2
run_case mixed-all-deletes mixed-content1-block0.porc 3 1 true 3
