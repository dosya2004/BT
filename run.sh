#!/usr/bin/env bash
# Build and run the Wi-Fi 5/6 simulations with ns-3.
#
#   ./run.sh build                       compile both programs
#   ./run.sh sim [options]               one AP, N clients pinging it (sim/wifi-ping.cc)
#   ./run.sh venue [options]             library, office or lecture hall (sim/venue.cc)
#   ./run.sh scenario FILE [sweep options]  run a scenario file (scenarios/*.conf)
#   ./run.sh sweep [--program=venue] --out=DIR [sweep options] [--option=v1,v2,...]
#                                        parameter sweep, in parallel (see README)
#   ./run.sh aggregate FILE.csv          mean and 95% CI per configuration
#   ./run.sh bianchi [options]           analytical saturation throughput (tools/bianchi.py)
#   ./run.sh cost [options]              equipment cost per scenario (tools/cost.py)
#   ./run.sh test                        quick end-to-end check
#   ./run.sh help [venue]                program options
#
# NS3_DIR points to the ns-3 tree (default ~/ns-3.49; /opt/ns-3.49 in Docker).
set -euo pipefail

NS3_DIR="${NS3_DIR:-$HOME/ns-3.49}"
HERE="$(cd "$(dirname "$0")" && pwd)"
PY="python3 -I"
PROGRAMS=(wifi-ping venue)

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

# Fixes to ns-3 itself (patches/*.patch, see README "Workarounds"); each is
# applied once to the ns-3 tree. Undo with: cd $NS3_DIR && patch -p1 -R < PATCH
apply_patches() {
  local p
  for p in "$HERE"/patches/*.patch; do
    [ -e "$p" ] || continue
    if (cd "$NS3_DIR" && patch -p1 -R -f -s --dry-run < "$p") >/dev/null 2>&1; then
      continue  # already applied
    fi
    (cd "$NS3_DIR" && patch -p1 -f -s --dry-run < "$p") >/dev/null 2>&1 \
      || die "cannot apply $(basename "$p") to $NS3_DIR (different ns-3 version?)"
    (cd "$NS3_DIR" && patch -p1 -f -s < "$p")
    echo "applied $(basename "$p") to $NS3_DIR (ns-3 will recompile the module)" >&2
  done
}

build() {
  apply_patches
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
  venue)
    run_one venue venue.csv "$@" ;;
  scenario)
    [ $# -ge 1 ] || die "usage: ./run.sh scenario FILE [sweep options]"
    file=$1; shift
    [ -f "$file" ] || { [ -f "$HERE/scenarios/$file" ] && file="$HERE/scenarios/$file"; } \
      || { [ -f "$HERE/scenarios/$file.conf" ] && file="$HERE/scenarios/$file.conf"; } \
      || die "scenario $file not found"
    prog=$(sed -n 's/^[[:space:]]*program[[:space:]]*=[[:space:]]*\([a-z-]*\).*/\1/p' "$file" | head -1)
    case "$prog" in wifi-ping|venue) ;; *) die "$file: needs 'program = wifi-ping' or 'program = venue'" ;; esac
    build
    bin=$(binary "$prog") || exit 1
    out=(); printf '%s\n' "$@" | grep -q -- '^--out' || out=(--out "$HERE/results/$(basename "$file" .conf)")
    exec $PY "$HERE/tools/sweep.py" --binary "$bin" --scenario "$file" ${out[@]+"${out[@]}"} ${@+"$@"} ;;
  sweep)
    prog=wifi-ping; rest=()
    for a in "$@"; do
      case "$a" in
        --program=*) prog="${a#--program=}" ;;
        *) rest+=("$a") ;;
      esac
    done
    case "$prog" in wifi-ping|venue) ;; *) die "--program must be wifi-ping or venue" ;; esac
    build
    bin=$(binary "$prog") || exit 1
    exec $PY "$HERE/tools/sweep.py" --binary "$bin" ${rest[@]+"${rest[@]}"} ;;
  aggregate)
    exec $PY "$HERE/tools/aggregate.py" "$@" ;;
  bianchi)
    exec $PY "$HERE/tools/bianchi.py" "$@" ;;
  cost)
    exec $PY "$HERE/tools/cost.py" "$@" ;;
  test)
    build
    a=$(binary wifi-ping) || exit 1
    b=$(binary venue) || exit 1
    exec $PY "$HERE/tools/sweep.py" --binary "$a" --venue-binary "$b" --selftest ;;
  help|-h|--help)
    sed -n '2,16p' "$0"
    prog=wifi-ping; [ "${1:-}" = venue ] && prog=venue
    if b=$(binary "$prog" 2>/dev/null); then echo; "$b" --help; fi ;;
  *)
    die "unknown command: $cmd (try ./run.sh help)" ;;
esac
