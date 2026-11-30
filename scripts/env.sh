# Sourced by the build scripts: where the tree, the third-party inputs and the tools live.
# Every value can be overridden from the environment; the defaults keep everything inside the repo's git-ignored work/.
#   DSLINUX_TREE   the patched DSLinux tree (default work/dslinux)
#   THIRD_PARTY    downloads and host tools (default work/third_party), filled by scripts/fetch-deps.sh
#   TOOLCHAIN_DIR  the extracted 2008 toolchain (the folder that holds bin/arm-linux-elf-gcc)
#   NDSTOOL        BlocksDS ndstool on the host (writes DSi headers)
#   BUSYBOX_TAR    the BusyBox 1.36.1 release tarball
#   DOCKER_IMAGE   the Wheezy i386 build image (default dslinux-wheezy, built from scripts/Dockerfile)
DSIX_ROOT="${DSIX_ROOT:-$(cd "$(dirname "$0")/.." && pwd)}"
DSLINUX_TREE="${DSLINUX_TREE:-$DSIX_ROOT/work/dslinux}"
THIRD_PARTY="${THIRD_PARTY:-$DSIX_ROOT/work/third_party}"
BUSYBOX_TAR="${BUSYBOX_TAR:-$THIRD_PARTY/busybox-1.36.1.tar.bz2}"
NDSTOOL="${NDSTOOL:-$THIRD_PARTY/ndstool/ndstool}"
DOCKER_IMAGE="${DOCKER_IMAGE:-dslinux-wheezy}"
if [ -z "$TOOLCHAIN_DIR" ]; then
	_gcc=$(find "$THIRD_PARTY/toolchain" -path '*/bin/arm-linux-elf-gcc' 2>/dev/null | head -1)
	[ -n "$_gcc" ] && TOOLCHAIN_DIR=$(dirname "$(dirname "$_gcc")")
fi
export DSIX_ROOT DSLINUX_TREE THIRD_PARTY BUSYBOX_TAR NDSTOOL DOCKER_IMAGE TOOLCHAIN_DIR
