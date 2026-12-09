#!/usr/bin/env bash
# Build and run the Wi-Fi 5/6 ping simulation with ns-3.
#
#   ./run.sh build                       compile sim/wifi-ping.cc
#   ./run.sh sim [options]               one run, e.g. --standard=ac --numClients=20
#   ./run.sh sweep --out=DIR [sweep options] [--option=v1,v2,...]
#                                        parameter sweep, in parallel (see README)
#   ./run.sh aggregate FILE.csv          mean and 95% CI per configuration
#   ./run.sh test                        quick end-to-end check
#   ./run.sh help                        program options
#
# NS3_DIR points to the ns-3 tree (default ~/ns-3.49; /opt/ns-3.49 in Docker).
set -euo pipefail

NS3_DIR="${NS3_DIR:-$HOME/ns-3.49}"
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/sim/wifi-ping.cc"
PY="python3 -I"

die() { echo "error: $*" >&2; exit 1; }
[ -x "$NS3_DIR/ns3" ] || die "ns-3 not found at $NS3_DIR (set NS3_DIR)"

# Path of the compiled program (name depends on the ns-3 build profile).
binary() {
  local b
  # ns3.49-wifi-ping-optimized, -debug, ... or no suffix (release profile)
  b=$(ls "$NS3_DIR"/build/scratch/ns3*-wifi-ping "$NS3_DIR"/build/scratch/ns3*-wifi-ping-* \
        2>/dev/null | head -1 || true)
  [ -n "$b" ] || die "program not built; run ./run.sh build"
  echo "$b"
}

build() {
  # Copy only if changed, so ns-3 does not rebuild needlessly.
  if ! cmp -s "$SRC" "$NS3_DIR/scratch/wifi-ping.cc"; then
    cp "$SRC" "$NS3_DIR/scratch/wifi-ping.cc"
  fi
  local log; log=$(mktemp)
  if ! (cd "$NS3_DIR" && ./ns3 build wifi-ping) >"$log" 2>&1; then
    cat "$log" >&2; rm -f "$log"; die "build failed"
  fi
  rm -f "$log"
}

cmd="${1:-help}"; shift || true
case "$cmd" in
  build)
    build; bin=$(binary) || exit 1; echo "built: $bin" ;;
  sim)
    build
    mkdir -p "$HERE/results"
    args=("$@")
    printf '%s\n' "${args[@]:-}" | grep -q -- '^--output=' \
      || args+=("--output=$HERE/results/results.csv")
    bin=$(binary) || exit 1
    exec "$bin" "${args[@]}" ;;
  sweep)
    build
    bin=$(binary) || exit 1
    exec $PY "$HERE/tools/sweep.py" --binary "$bin" "$@" ;;
  aggregate)
    exec $PY "$HERE/tools/aggregate.py" "$@" ;;
  test)
    build
    bin=$(binary) || exit 1
    exec $PY "$HERE/tools/sweep.py" --binary "$bin" --selftest ;;
  help|-h|--help)
    sed -n '2,12p' "$0"
    if b=$(binary 2>/dev/null); then echo; "$b" --help; fi ;;
  *)
    die "unknown command: $cmd (try ./run.sh help)" ;;
esac
