#!/bin/sh
# Checks every proof in tools/verify (Lean 4, its standard library only: no Mathlib, nothing to download).
# Run from anywhere: tools/verify/run.sh. Needs lean and lake on PATH (elan puts them in ~/.elan/bin).
set -e
cd "$(dirname "$0")"
PATH="$HOME/.elan/bin:$PATH"
if ! command -v lake > /dev/null; then
  echo "verify: lake not found (install Lean with elan: https://lean-lang.org/install)" >&2
  exit 1
fi
start=$(date +%s)
lake build
echo "verify: every proof checked ($(( $(date +%s) - start )) s)"
