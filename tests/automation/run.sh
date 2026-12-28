#!/usr/bin/env bash
# Automation checks: replays are deterministic and input scripts drive the samples.
# Needs a Linux verification build (./build -verification) and a GPU; runs headless, so nothing shows.
#
#   tests/automation/run.sh            everything, a few parts at a time; exit status = failed checks
#   tests/automation/run.sh ui 3d      only those parts: checks/<name>.sh, or a game's or app's own
#                                      (games/<name>/tests/check.sh, apps/<name>/tests/check.sh)
#   EK_LANES=2 tests/automation/run.sh "all lanes" is 2 lanes (default: all of the machine's, and fewer parts at a time)
#   EK_CHECK_JOBS=1                    parts at a time
#
# A part is sourced with check, $OUT, $TMP (its own folder) and $ALL (lanes). Parts share nothing.
set -uo pipefail
cd "$(dirname "$0")/../.."
OUT=${OUT:-out/linux-verification}
ALL=${EK_LANES:-}
TMP=$(mktemp -d)
trap '[[ ${EK_KEEP_TMP:-} ]] || rm -rf "$TMP"' EXIT
failed=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failed=$((failed + 1)); fi; }

part_file() {
  local f
  for f in "tests/automation/checks/$1.sh" "games/$1/tests/check.sh" "apps/$1/tests/check.sh"; do
    [[ -f $f ]] && echo "$f" && return
  done
}

if [[ $# == 1 ]]; then
  file=$(part_file "$1")
  if [[ ! $file ]]; then
    echo "FAIL no part called $1: $(ls tests/automation/checks | sed 's/\.sh$//' | tr '\n' ' ')"
    exit 1
  fi
  source "$file"
  exit "$failed"
fi

# The slowest first; gpu by itself at the end.
parts=("$@")
if [[ $# == 0 ]]; then
  for f in apps/*/tests/check.sh games/*/tests/check.sh; do [[ -f $f ]] && parts+=("$(basename "$(dirname "$(dirname "$f")")")"); done
  for f in tests/automation/checks/*.sh; do parts+=("$(basename "$f" .sh)"); done
fi
cores=$(nproc)
jobs=$((cores / 3 < 6 ? cores / 3 : 6))
[[ $ALL ]] || jobs=2
# About 2 GB each with the sanitizers: a machine out of memory kills whatever it likes.
memory=$(awk '/MemAvailable/ { print int($2 / 2097152) }' /proc/meminfo)
((memory < jobs)) && jobs=$memory
jobs=${EK_CHECK_JOBS:-$jobs}
run_part() {
  local start=$SECONDS
  tests/automation/run.sh "$1" > "$TMP/$1.out" 2>&1
  echo $? > "$TMP/$1.status"
  { cat "$TMP/$1.out"; echo "     ($1: $((SECONDS - start)) s)"; } > "$TMP/$1.said"
  cat "$TMP/$1.said" # in one go: parts end at any time
}
for p in "${parts[@]}"; do
  [[ $p == gpu ]] && continue
  while (($(jobs -rp | wc -l) >= (jobs > 0 ? jobs : 1))); do wait -n; done
  run_part "$p" &
done
wait
for p in "${parts[@]}"; do [[ $p == gpu ]] && run_part gpu; done
for p in "${parts[@]}"; do failed=$((failed + $(cat "$TMP/$p.status" 2>/dev/null || echo 1))); done

[[ $failed == 0 ]] && echo "all automation checks passed"
exit $((failed < 255 ? failed : 255))
