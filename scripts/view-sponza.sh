#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
BENCH="$ROOT/build/yiri_bench"
if [[ ! -x "$BENCH" ]]; then
  echo "build yiri_bench first: cmake --build build --target yiri_bench" >&2
  exit 1
fi
if [[ -x "$ROOT/build/yiric" ]]; then
  export YIRI_YIRIC="$ROOT/build/yiric"
fi
"$BENCH" --view "$@"
BMP="$ROOT/build/bench/view_primary.bmp"
if [[ ! -f "$BMP" ]]; then
  echo "expected $BMP" >&2
  exit 1
fi
echo "wrote $BMP"
