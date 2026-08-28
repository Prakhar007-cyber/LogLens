#!/usr/bin/env bash
# Reproduces the numbers in the README "Benchmarks" section.
#   bench/run_benchmarks.sh [lines]
# Builds the engine in Release, runs the in-process benchmark three times
# and the TCP load generator against a local engine. Results go to stdout;
# copy them into bench/results/<date>-<machine>.md together with hardware info.
set -euo pipefail
LINES=${1:-1000000}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD="$ROOT/engine/build-release"
EXE=""; [[ "${OS:-}" == "Windows_NT" ]] && EXE=".exe"
DATA=$(mktemp -d)
trap 'rm -rf "$DATA"; [[ -n "${ENGINE_PID:-}" ]] && kill "$ENGINE_PID" 2>/dev/null || true' EXIT

cmake -S "$ROOT/engine" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DLOGLENS_BUILD_TESTS=OFF -DLOGLENS_BUILD_BENCH=ON >/dev/null
cmake --build "$BUILD" >/dev/null

for run in 1 2 3; do
  echo "## benchtool run $run"
  "$BUILD/loglens-benchtool$EXE" --dir "$DATA/bench" --lines "$LINES" \
      --producers 4 --batch 1000 --fsync always --query-runs 200 | grep -v '^generating'
done

for conns in 4 8; do
  rm -rf "$DATA/net"
  "$BUILD/loglens-engine$EXE" --data-dir "$DATA/net" --port 7272 --metrics-port 0 --fsync always >/dev/null 2>&1 &
  ENGINE_PID=$!
  sleep 1.5
  echo "## loadgen, $conns connections"
  "$BUILD/loglens-loadgen$EXE" --port 7272 --connections "$conns" --batch 1000 --lines "$LINES"
  kill "$ENGINE_PID"; wait "$ENGINE_PID" 2>/dev/null || true; ENGINE_PID=""
done

echo "## microbenchmarks"
"$BUILD/bench/loglens_bench$EXE" --benchmark_min_time=0.5s
