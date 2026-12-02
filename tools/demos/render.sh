#!/usr/bin/env bash
# Renders the demos to videos: every tools/demos/<sample>.ekin replayed
# headless through its sample, every frame and its sound captured offline (no
# dropped frames, the same file each time) to out/demos/<sample>.mp4.
#
#   tools/demos/render.sh [sample...]     e.g. tools/demos/render.sh 25_latex
#
# One at a time, niced, on EK_LANES lanes (default 2) so the desktop stays
# usable. Release binaries (./build -release) render far faster.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${OUT:-out/linux}   # OUT=out/linux-release after ./build -release
DEMOS=out/demos
mkdir -p "$DEMOS"
names=("$@")
if (( ${#names[@]} == 0 )); then
  for script in tools/demos/*.ekin; do names+=("$(basename "$script" .ekin)"); done
fi
failed=0
for name in "${names[@]}"; do
  video=$DEMOS/$name.mp4
  rm -f "$video"
  start=$SECONDS
  if EK_HEADLESS=1 EK_LANES=${EK_LANES:-2} EK_REPLAY=$PWD/tools/demos/$name.ekin EK_CAPTURE=$PWD/$video \
      nice -n 15 "$OUT/$name" > "$DEMOS/$name.log" 2>&1 && [[ -s $video ]]; then
    echo "$video: $(du -h "$video" | cut -f1), rendered in $(( SECONDS - start )) s"
  else
    echo "FAILED: $name (see $DEMOS/$name.log)" >&2
    failed=1
  fi
done
exit $failed
