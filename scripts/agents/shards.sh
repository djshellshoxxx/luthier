#!/bin/bash
# Run the whole LuthierTests suite as N exact, disjoint shards in parallel processes.
#
# Usage: scripts/agents/shards.sh <test-binary> <shards> <output-dir> [suite-filter-regex]
# Exit:  0 when every shard exits 0, else 1. Per-shard logs: <output-dir>/shard-K.log
#
# Each shard runs the binary with --skip=<suite> for every suite that belongs to another shard
# (suites are dealt round-robin in registration order), so the union is exactly the full suite
# list and no test runs twice. A shard with no summary line crashed or was killed.
# Each shard has its own HOME, and runs from the build directory (see test.sh for why).
set -uo pipefail
die() { echo "shards.sh: $*" >&2; exit 2; }
[[ $# -ge 3 && $# -le 4 ]] || die 'expected <test-binary> <shards> <output-dir> [suite-filter-regex]'
BIN="$1"; N="$2"; OUT="$3"; FILTER="${4:-.}"
[[ "$N" =~ ^[1-9][0-9]*$ ]] && [ "$N" -gt 0 ] 2>/dev/null || die 'shards must be a positive integer'
mkdir -p "$OUT" || die "cannot create $OUT"
[ -x "$BIN" ] || { echo "shards.sh: not executable: $BIN" >&2; exit 2; }
BIN="$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")"
OUT="$(cd "$OUT" && pwd)"
BUILD_DIR="$(cd "$(dirname "$BIN")/../.." && pwd)"

( cd "$BUILD_DIR" && xvfb-run -a "$BIN" --list ) > "$OUT/list.log" 2> "$OUT/list.err" || die 'listing tests failed'
sed -n 's/ :: .*$//p' "$OUT/list.log" > "$OUT/test-suites.all" || die 'cannot save test list'
listed=$(awk '/^[0-9]+ tests$/ {print $1}' "$OUT/list.log")
count=$(awk 'END {print NR}' "$OUT/test-suites.all")
[[ "$listed" == "$count" && "$count" != 0 ]] || die 'incomplete or empty test list'
awk '!seen[$0]++' "$OUT/test-suites.all" > "$OUT/suites.all" || die 'cannot save suite list'
grep -E -- "$FILTER" "$OUT/suites.all" > "$OUT/suites.sel" || die 'invalid filter or no suites selected'
total=$(awk 'END {print NR}' "$OUT/suites.sel")
[ "$N" -le "$total" ] || N="$total"
echo "shards.sh: $total suites in $N shards" >&2

pids=()
for (( k=0; k<N; ++k )); do
    awk -v n="$N" -v k="$k" '(NR - 1) % n == k' "$OUT/suites.sel" > "$OUT/shard-$k.suites" || die "cannot save shard selection"
    args=()
    while IFS= read -r s; do
        grep -qxF -- "$s" "$OUT/shard-$k.suites" || args+=("--skip=$s")
    done < "$OUT/suites.all"
    mkdir -p "$OUT/home-$k" || die "cannot create shard home"
    ( cd "$BUILD_DIR" && HOME="$OUT/home-$k" XDG_CONFIG_HOME="$OUT/home-$k/.config" \
      XDG_DATA_HOME="$OUT/home-$k/.local/share" XDG_CACHE_HOME="$OUT/home-$k/.cache" \
      xvfb-run -a "$BIN" ${args[@]+"${args[@]}"} > "$OUT/shard-$k.log" 2> "$OUT/shard-$k.err" ) &
    pids+=("$!")
done
rc=0
for (( k=0; k<N; ++k )); do
    child=0
    wait "${pids[k]}" || child=$?
    expected=$(awk 'NR==FNR {suite[$0]=1; next} $0 in suite {n++} END {print n+0}' \
        "$OUT/shard-$k.suites" "$OUT/test-suites.all")
    actual=$(awk '/^ ALL PASSED$/ {if (getline && $0 ~ /^ [0-9]+ tests, [0-9]+ checks,/) print $1}' "$OUT/shard-$k.log")
    if [[ "$child" == 0 && "$actual" != "$expected" ]]; then
        echo "shard $k: expected $expected passed tests, found ${actual:-no successful summary}" >&2
        child=1
    fi
    echo "$child" > "$OUT/shard-$k.rc" || die 'cannot save shard status'
    echo "shard $k: rc=$child passed=${actual:-unknown} expected=$expected"
    [ "$child" -eq 0 ] || rc=1
done
exit "$rc"
