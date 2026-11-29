#!/bin/sh
# Run a command inside the QNX build container with the SDP and licence from the host.
#   docker/qnx-build.sh make -C qnx            # build all target binaries
#   docker/qnx-build.sh qcc --version
set -e
cd "$(dirname "$0")/.."
docker image inspect pulsekeeper-qnx >/dev/null 2>&1 || docker build --platform linux/amd64 -t pulsekeeper-qnx docker
exec docker run --rm --platform linux/amd64 -u "$(id -u):$(id -g)" -e HOME="$HOME" -e USER="$USER" \
  -v "$HOME:$HOME" -w "$PWD" pulsekeeper-qnx \
  bash -c "source \"$HOME/qnx800/qnxsdp-env.sh\" >/dev/null && \"\$@\"" bash "$@"
