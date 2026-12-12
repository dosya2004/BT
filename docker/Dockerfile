# ns-3 environment for the Wi-Fi 5 / Wi-Fi 6 simulations (wifi-ping and venue).
#
# The image contains only ns-3; the simulation sources are mounted at /work at
# run time (see ../docker.sh), so editing sim/*.cc needs no image rebuild.
FROM ubuntu:24.04

ARG NS3_VERSION=3.49
# Parallel compile jobs. The ns-3 wifi module needs ~1 GB RAM per job.
ARG JOBS=2

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        g++ cmake ninja-build python3 git ca-certificates patch \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /opt
RUN git clone --depth 1 --branch ns-${NS3_VERSION} \
        https://gitlab.com/nsnam/ns-3-dev.git ns-${NS3_VERSION} \
 && rm -rf ns-${NS3_VERSION}/.git

WORKDIR /opt/ns-${NS3_VERSION}
# Fixes to ns-3 itself (see patches/ and README, "Workarounds").
COPY patches/ /tmp/patches/
# run.sh checks the same patches with patch(1) and finds them already applied.
RUN for p in /tmp/patches/*.patch; do patch -p1 -f < "$p" || exit 1; done
# Only the modules the simulations use. "release" = -O3 with asserts/logging off,
# like "optimized" but without -march=native, so the image runs on any CPU of the
# same architecture.
RUN ./ns3 configure --build-profile=release \
        --enable-modules="core;network;internet;wifi;mobility;internet-apps;applications;point-to-point;propagation;spectrum;config-store" \
        --disable-examples --disable-tests \
 && ./ns3 build -j ${JOBS}

ENV NS3_DIR=/opt/ns-${NS3_VERSION}
WORKDIR /work
ENTRYPOINT ["/work/run.sh"]
