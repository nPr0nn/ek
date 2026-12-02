#!/usr/bin/env bash
# Benchmarks the 2D renderer with sample 09 (headless, release build): one run per
# configuration, the last EK_PERF line of each. Needs ./build -release.
#
#   tools/testing/stress_bench.sh [lanes...]     default: 1 and all
#   COUNTS="125k 500k" MODES="plain depth" FRAMES=600 tools/testing/stress_bench.sh 19
#   TINY=1 ...   2x2 sprites: the GPU's fill rate out of the way (CPU numbers)
#
# Counts: halvings and doublings of sample 09's start (500k): 31k 62k 125k 250k 500k 1000k (past a
# frame's memory, ~950k: skipped). Before 2026-11-22 the sample started at 100k and so did these.
# Modes: plain (one texture, call order), depth (y-sorted), mixed (four textures
# interleaved), many (64 textures interleaved), rotate, text (12 px labels, ~3.9 glyphs each). Game time excludes waiting for the GPU (that is acquire).
set -uo pipefail
cd "$(dirname "$0")/../.."
BIN=${BIN:-out/linux-release/09_stress}
FRAMES=${FRAMES:-600}
COUNTS=${COUNTS:-"125k 250k 500k"}
MODES=${MODES:-"plain depth mixed rotate"}
LANES=("$@")
[[ ${#LANES[@]} == 0 ]] && LANES=(1 "")
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for lanes in "${LANES[@]}"; do
  for count in $COUNTS; do
    case $count in
      500k) ups=0; downs=0 ;; 1000k) ups=1; downs=0 ;;
      250k) ups=0; downs=1 ;; 125k) ups=0; downs=2 ;; 62k) ups=0; downs=3 ;; 31k) ups=0; downs=4 ;;
      *) echo "unknown count $count"; exit 1 ;;
    esac
    ups=${ups:-0}
    downs=${downs:-0}
    for mode in $MODES; do
      {
        echo "0 resize 1280 720"
        echo "0 key H" # the dev panel off: numbers of the sprites alone
        f=1
        for ((i = 0; i < ups; i++)); do echo "$f key UP"; f=$((f + 2)); done
        for ((i = 0; i < downs; i++)); do echo "$f key DOWN"; f=$((f + 2)); done
        case $mode in depth) echo "$f key Y" ;; mixed) echo "$f key T" ;; many) echo "$f key T"; echo "$((f + 1)) key T" ;; rotate) echo "$f key R" ;; text) echo "$f key X" ;; esac
        [[ -n "${TINY:-}" ]] && echo "$((f + 1)) key S"
        echo "$FRAMES quit"
      } > "$TMP/run.ekin"
      line=$(EK_LANES=$lanes EK_HEADLESS=1 EK_PERF=1 EK_REPLAY="$TMP/run.ekin" "$BIN" 2>&1 | grep 'perf:.* fps' | tail -1)
      printf '%-5s %-6s %-6s %s\n' "${lanes:-all}" "$count" "$mode" "$(sed -E 's/.*perf: //' <<< "$line")"
    done
  done
done
