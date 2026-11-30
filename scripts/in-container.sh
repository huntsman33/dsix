#!/bin/sh
# Run a command in the Wheezy build container with the DSLinux tree and the 2008 toolchain mounted.
# Usage: scripts/in-container.sh [-t] command...     (-t = interactive tty, needed for menuconfig)
. "$(dirname "$0")/env.sh"
ROOT="$DSIX_ROOT"
TC="$TOOLCHAIN_DIR"
[ -d "$TC/bin" ] || { echo "no toolchain: run scripts/fetch-deps.sh first (or set TOOLCHAIN_DIR)" >&2; exit 1; }
mkdir -p "$ROOT/out"
TTY=""; [ "$1" = "-t" ] && { TTY="-t"; shift; }
exec docker run --rm -i $TTY --user "$(id -u):$(id -g)" -e HOME=/tmp \
  -v "$DSLINUX_TREE:/work" -v "$TC:/opt/toolchain:ro" -v "$ROOT/out:/out" \
  -e PATH=/opt/toolchain/bin:/usr/local/bin:/usr/bin:/bin -e TERM=xterm \
  "$DOCKER_IMAGE" sh -c "$*"
