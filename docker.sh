#!/usr/bin/env bash
# Run the simulations inside the Docker image instead of a local ns-3.
#
#   ./docker.sh build                    build the image (once; ~15-40 min)
#   ./docker.sh shell                    interactive shell in the container
#   ./docker.sh <run.sh command> ...     anything run.sh accepts, e.g.
#       ./docker.sh test
#       ./docker.sh sim --standard=ac --numClients=20
#       ./docker.sh venue --layout=office --standard=ax
#       ./docker.sh scenario library-load
#       ./docker.sh sweep --out=results/s1 --standard=ac,ax --numClients=10,20
#
# The repository is mounted at /work, so results land in ./results on the host
# and code changes need no image rebuild. Parallel sweeps use the CPUs given to
# Docker (Colima: colima start --cpu N --memory M).
set -euo pipefail

IMAGE="${IMAGE:-bt-ns3:3.49}"
HERE="$(cd "$(dirname "$0")" && pwd)"
TTY=(); [ -t 0 ] && [ -t 1 ] && TTY=(-it)   # lets Ctrl-C stop a sweep cleanly

case "${1:-}" in
  build)
    docker build -t "$IMAGE" --build-arg JOBS="${JOBS:-2}" -f "$HERE/docker/Dockerfile" "$HERE"
    ;;
  shell)
    docker run --rm -it -v "$HERE:/work" --entrypoint bash "$IMAGE"
    ;;
  ""|-h|--help)
    sed -n '2,14p' "$0"
    ;;
  *)
    docker image inspect "$IMAGE" >/dev/null 2>&1 \
      || { echo "error: image $IMAGE not found; run ./docker.sh build first" >&2; exit 1; }
    docker run --rm ${TTY[@]+"${TTY[@]}"} -v "$HERE:/work" -w /work "$IMAGE" "$@"
    ;;
esac
