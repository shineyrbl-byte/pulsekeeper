# Linux build environment for QNX SDP 8.0 on any Docker host (including Apple Silicon via Rosetta).
# The SDP itself is NOT in the image: it is installed by the QNX Software Center into ~/qnx800 on the host
# and mounted in, together with your QNX licence (~/.qnx). See docker/qnx-build.sh.
FROM --platform=linux/amd64 ubuntu:22.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      make python3 file ca-certificates openssh-client sshpass xorriso mtools dosfstools \
      && rm -rf /var/lib/apt/lists/*
