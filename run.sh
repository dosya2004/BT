#!/usr/bin/env bash
# Build and run the Wi-Fi 5/6 simulations with ns-3.
#
#   ./run.sh build                       compile both programs
#   ./run.sh sim [options]               one AP, N clients pinging it (sim/wifi-ping.cc)
#   ./run.sh library [options]           busy university library (sim/library.cc)
#   ./run.sh sweep [--program=library] --out=DIR [sweep options] [--option=v1,v2,...]
#                                        parameter sweep, in parallel (see README)
#   ./run.sh aggregate FILE.csv          mean and 95% CI per configuration
#   ./run.sh test                        quick end-to-end check
#   ./run.sh help [library]              program options
#
# NS3_DIR points to the ns-3 tree (default ~/ns-3.49; /opt/ns-3.49 in Docker).
set -euo pipefail

NS3_DIR="${NS3_DIR:-$HOME/ns-3.49}"
HERE="$(cd "$(dirname "$0")" && pwd)"
PY="python3 -I"
PROGRAMS=(wifi-ping library)

die() { echo "error: $*" >&2; exit 1; }
[ -x "$NS3_DIR/ns3" ] || die "ns-3 not found at $NS3_DIR (set NS3_DIR)"

# Path of a compiled program (name depends on the ns-3 build profile).
binary() {
  local b
  # ns3.49-<name>-optimized, -debug, ... or no suffix (release profile)
  b=$(ls "$NS3_DIR"/build/scratch/ns3*-"$1" "$NS3_DIR"/build/scratch/ns3*-"$1"-* \
        2>/dev/null | head -1 || true)
  [ -n "$b" ] || die "program $1 not built; run ./run.sh build"
  echo "$b"
}

build() {
  # Copy only if changed, so ns-3 does not rebuild needlessly.
  local f
  for f in "$HERE"/sim/*.cc "$HERE"/sim/*.h; do
    cmp -s "$f" "$NS3_DIR/scratch/$(basename "$f")" || cp "$f" "$NS3_DIR/scratch/"
  done
  local log; log=$(mktemp)
  if ! (cd "$NS3_DIR" && ./ns3 build "${PROGRAMS[@]}") >"$log" 2>&1; then
    cat "$log" >&2; rm -f "$log"; die "build failed"
  fi
  rm -f "$log"
}

# Runs one program, adding --output under results/ unless one is given.
run_one() {
  local prog=$1 default_out=$2; shift 2
  build
  mkdir -p "$HERE/results"
  local args=("$@")
  printf '%s\n' "${args[@]:-}" | grep -q -- '^--output=' \
    || args+=("--output=$HERE/results/$default_out")
  local bin; bin=$(binary "$prog") || exit 1
  exec "$bin" "${args[@]}"
}

cmd="${1:-help}"; shift || true
case "$cmd" in
  build)
    build
    for p in "${PROGRAMS[@]}"; do b=$(binary "$p") || exit 1; echo "built: $b"; done ;;
  sim)
    run_one wifi-ping results.csv "$@" ;;
  library)
    run_one library library.csv "$@" ;;
  sweep)
    prog=wifi-ping; rest=()
    for a in "$@"; do
      case "$a" in
        --program=*) prog="${a#--program=}" ;;
        *) rest+=("$a") ;;
      esac
    done
    case "$prog" in wifi-ping|library) ;; *) die "--program must be wifi-ping or library" ;; esac
    build
    bin=$(binary "$prog") || exit 1
    exec $PY "$HERE/tools/sweep.py" --binary "$bin" ${rest[@]+"${rest[@]}"} ;;
  aggregate)
    exec $PY "$HERE/tools/aggregate.py" "$@" ;;
  test)
    build
    a=$(binary wifi-ping) || exit 1
    b=$(binary library) || exit 1
    exec $PY "$HERE/tools/sweep.py" --binary "$a" --library-binary "$b" --selftest ;;
  help|-h|--help)
    sed -n '2,13p' "$0"
    prog=wifi-ping; [ "${1:-}" = library ] && prog=library
    if b=$(binary "$prog" 2>/dev/null); then echo; "$b" --help; fi ;;
  *)
    die "unknown command: $cmd (try ./run.sh help)" ;;
esac
