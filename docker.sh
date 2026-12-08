#!/usr/bin/env bash
# Run the simulations inside the Docker image instead of a local ns-3.
#
#   ./docker.sh build                    build the image (once, ~20-40 min)
#   ./docker.sh wifi5 [args...]          e.g. ./docker.sh wifi5 --numClients=20 --run=3
#   ./docker.sh sweep wifi5 [runs]       clients 5..50 x runs (default 5)
#   ./docker.sh shell                    interactive shell in the container
#
# Results are written to ./results on the host.
set -euo pipefail

IMAGE="${IMAGE:-bt-ns3:3.49}"
HERE="$(cd "$(dirname "$0")" && pwd)"

case "${1:-}" in
  build)
    docker build -t "$IMAGE" --build-arg JOBS="${JOBS:-2}" "$HERE/docker"
    ;;
  shell)
    docker run --rm -it -v "$HERE:/work" --entrypoint bash "$IMAGE"
    ;;
  "")
    sed -n '2,9p' "$0"; exit 1
    ;;
  *)
    docker image inspect "$IMAGE" >/dev/null 2>&1 \
      || { echo "Image $IMAGE not found: run ./docker.sh build first"; exit 1; }
    docker run --rm -v "$HERE:/work" "$IMAGE" "$@"
    ;;
esac
