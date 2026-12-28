#!/bin/sh
# Every .bento shader (the engine's, the samples', games', apps' and tests/shaders/coverage.bento) through
# `ek_shaderc --target wgsl`, then compiled by real browsers' WebGPU (Chromium's Tint; Firefox's naga when Firefox is
# installed): the WGSL target has no validator of its own. Exit status: 0 when every file compiles and every entry
# point makes a pipeline. Needs out/tools/ek_shaderc (./build 02_triangle makes it), out/tools/ek_serve, Node and Chromium.
set -u
cd "$(dirname "$0")/../.."
out=out/shader-check
port=${PORT:-8732}
[ -x out/tools/ek_shaderc ] || ./build 02_triangle >/dev/null || exit 1
[ -x out/tools/ek_serve ] || ./build tools >/dev/null || exit 1
rm -rf "${out:?}" && mkdir -p "$out" || exit 1
cp tests/shaders/wgsl_check.html "$out/index.html"

failed=0 query=''
for f in ek/shaders/*.bento samples/*/*.bento games/*/*.bento apps/*/*.bento tests/shaders/*.bento; do
  [ -f "$f" ] || continue
  case "$f" in *_shared.bento) continue ;; esac
  name=$(echo "$f" | tr '/' '_' | sed 's/\.bento$//')
  set -- --target wgsl -I ek/shaders -o "$out/$name.wgsl"
  grep -qE '^import ek_(sprite_)?shared;' "$f" && set -- "$@" --feature=ek_shared::Ek.Bindless=false
  if out/tools/ek_shaderc "$f" "$@"; then
    query="$query&f=$name.wgsl"
  else
    echo "FAIL $f: ek_shaderc"
    failed=1
  fi
done
[ -n "$query" ] || { echo "no shaders compiled"; exit 1; }

out/tools/ek_serve --no-isolation "$out" "$port" >/dev/null 2>&1 &
serve=$!
trap 'kill $serve 2>/dev/null' EXIT INT TERM
sleep 0.5
url="http://localhost:$port/?${query#&}"

check() { # browser, probe output
  echo "$2" | grep -E ' (OK|FAIL|NOTE) ' | sed "s/^.*\] /$1: /"
  echo "$2" | grep -q ' DONE' || { echo "$1: the page didn't finish"; failed=1; }
  echo "$2" | grep -q ' FAIL ' && failed=1
}
check chromium "$(node tools/testing/cr_probe.mjs "$url" --wait 9000 2>&1)"
if command -v firefox >/dev/null; then
  check firefox "$(node tools/testing/ff_probe.mjs "$url" --wait 5000 2>&1)"
fi
[ "$failed" = 0 ] && echo "shaders: every WGSL file compiles" || echo "shaders: failures above"
exit "$failed"
