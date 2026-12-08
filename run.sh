#!/usr/bin/env bash
# Build and run the Wi-Fi simulations with ns-3.
#
# Usage:
#   ./run.sh wifi5 [ns-3 args...]        e.g. ./run.sh wifi5 --numClients=20 --run=3
#   ./run.sh sweep wifi5 [runs]          clients 5..50, runs 1..N (default 5)
#
# NS3_DIR can point to another ns-3 checkout (default: ~/ns-3.49).
set -euo pipefail

NS3_DIR="${NS3_DIR:-$HOME/ns-3.49}"
HERE="$(cd "$(dirname "$0")" && pwd)"
RESULTS="$HERE/results"
mkdir -p "$RESULTS"

[ -x "$NS3_DIR/ns3" ] || { echo "ns-3 not found at $NS3_DIR (set NS3_DIR)"; exit 1; }

# ns-3 scratch target names cannot contain spaces, so copy under a clean name.
sync_source() {
  case "$1" in
    wifi5) cp "$HERE/Wi-Fi 5.cpp" "$NS3_DIR/scratch/wifi5.cc" ;;
    wifi6) cp "$HERE/Wi-Fi 6.cpp" "$NS3_DIR/scratch/wifi6.cc" ;;
    *) echo "unknown program: $1 (use wifi5 or wifi6)"; exit 1 ;;
  esac
}

if [ "${1:-}" = "sweep" ]; then
  prog="${2:?program}"; runs="${3:-5}"
  sync_source "$prog"
  out="$RESULTS/${prog}_sweep.csv"
  rm -f "$out"
  (cd "$NS3_DIR" && ./ns3 build "scratch/$prog" >/dev/null)
  for n in 5 10 15 20 25 30 40 50; do
    for r in $(seq 1 "$runs"); do
      echo ">> $prog clients=$n run=$r"
      (cd "$NS3_DIR" && ./ns3 run --no-build "scratch/$prog --numClients=$n --run=$r --output=$out") \
        | grep -E 'Packet Loss|Avg:' || true
    done
  done
  echo "Sweep results: $out"
  exit 0
fi

prog="${1:?usage: ./run.sh wifi5 [args...]}"; shift
sync_source "$prog"
args="$*"
case "$args" in *--output=*) ;; *) args="$args --output=$RESULTS/${prog}_results.csv" ;; esac
cd "$NS3_DIR" && ./ns3 run "scratch/$prog $args"
