#!/usr/bin/env bash
# What CI runs (.github/workflows/ci.yml), one job at a time, the same here as there.
#
#   tests/ci.sh packages     Ubuntu: installs what the jobs need (sudo)
#   tests/ci.sh JOB...       linux tsan gcc windows web builder headless; exit status 0 when all pass
#   tests/ci.sh              all of them
#
# builder and headless want an X server and a Vulkan 1.3 driver: without DISPLAY it starts Xvfb, and Mesa's lavapipe draws on
# machines without a GPU. The checks compare this machine's pixels with each other, never with stored ones.
set -uo pipefail
cd "$(dirname "$0")/.."

job_packages() {
  local sudo=""
  [[ $(id -u) == 0 ]] || sudo=sudo
  $sudo apt-get update
  $sudo env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    clang lld llvm libclang-rt-18-dev gcc libc6-dev python3 nodejs libx11-6 libxcursor1 libxi6 libvulkan1 mesa-vulkan-drivers vulkan-validationlayers xvfb xauth wine64-tools libwine-dev
}

with_x() {
  if [[ ${DISPLAY:-} ]]; then "$@"; else xvfb-run -a -s "-screen 0 1920x1200x24" "$@"; fi
}

bootstrap() { [[ -x build ]] || clang build.c -o build; }

# Warnings are errors; the unit tests and every damaged file under the address and undefined behaviour sanitizers.
job_linux() { ./build -verification -ci && ./build -verification -ci test; }

job_tsan() { ./build -tsan -ci ek_tests && out/linux-tsan/ek_tests; }

# The second compiler: the default build, and the hot reload's shared library.
job_gcc() { ./build -ci -cc gcc && ./build -ci -cc gcc test && ./build -hot -ci -cc gcc 05_shapes; }

# Cross-built against Wine's headers and import libraries; run under Wine where it is installed.
job_windows() {
  ./build -windows -ci || return 1
  if command -v wine >/dev/null 2>&1; then ./build -windows -ci test; fi
}

job_web() { ./build -web -ci && ./build -web -ci test; }

job_builder() { with_x tests/builder/run.sh; }

# Input scripts drive the samples. gpu (compute) and 3d are left to machines with a GPU: lavapipe takes too long.
job_headless() {
  ./build -verification -ci || return 1
  # lavapipe leaks 112 bytes of its own, from code already unloaded when they are reported: nothing to suppress by name.
  export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
  EK_LANES=${EK_LANES:-2} with_x tests/automation/run.sh ${CHECKS:-basics files ui media}
}

[[ $# == 0 ]] && set -- linux tsan gcc windows web builder headless
[[ $1 == packages ]] || bootstrap || exit 1
status=0
for job in "$@"; do
  if ! declare -F "job_$job" >/dev/null; then
    echo "no job called $job: packages linux tsan gcc windows web builder headless"
    exit 2
  fi
  start=$SECONDS
  if "job_$job"; then echo "== $job passed ($((SECONDS - start)) s)"; else echo "== $job FAILED ($((SECONDS - start)) s)"; status=1; fi
done
exit $status
