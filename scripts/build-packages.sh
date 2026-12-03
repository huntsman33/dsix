#!/bin/sh
# Builds the dspkg packages in packages/*/ (docs/DSPKG.md) into out/packages/: NAME_VERSION.dspkg and an INDEX.
# A package folder holds CONTROL, and either its files under root/ or a "build" script that the build container runs (sourced, in a
# copy of the folder, with $CC, $CFLAGS and $LDFLAGS for DSi flat binaries) to fill root/. An optional "fetch" script runs first,
# on the host, for downloads.
# The INDEX is signed when $DSPKG_SIGNING_KEY holds the key (the GitHub workflow), else left unsigned (sign it with dspkg-tool.py).
# Needs the first DSLinux build (uClibc), like scripts/build-tools.sh.
# Usage: scripts/build-packages.sh [NAME...]
set -e
. "$(dirname "$0")/env.sh"
cd "$DSIX_ROOT"
NAMES="$*"
[ -n "$NAMES" ] || NAMES=$(cd packages && ls -d */ | tr -d /)
rm -rf out/pkgsrc out/packages
mkdir -p out/pkgsrc out/packages
for n in $NAMES; do
	[ -f packages/$n/CONTROL ] || { echo "packages/$n: no CONTROL"; exit 1; }
	cp -a packages/$n out/pkgsrc/$n
	if [ -f packages/$n/fetch ]; then	# downloads, on the host (the container has no network)
		( cd out/pkgsrc/$n && DSIX_ROOT="$DSIX_ROOT" . ./fetch ) || { echo "packages/$n: fetch failed"; exit 1; }
	fi
	if [ -f packages/$n/build ]; then
		scripts/in-container.sh 'set -e; export ROOTDIR=/work CONFIG_LIBCDIR=uClibc CONFIG_DEFAULTS_LIBC_UCLIBC=y
CC="/work/tools/ucfront-gcc arm-linux-elf-gcc"
CFLAGS="-O2 -fomit-frame-pointer -fno-common -mswp-byte-writes -DCONFIG_NDS_ROM8BIT -mcpu=arm946e-s -mfpu=fpe3 -DEMBED -D__PIC__ -fpic -msingle-pic-base -Dlinux -D__linux__ -Dunix -D__uClinux__"
LDFLAGS="-O2 -mcpu=arm946e-s -mfpu=fpe3 -D__PIC__ -fpic -msingle-pic-base"
cd /out/pkgsrc/'"$n"' && . ./build' || { echo "packages/$n: build failed"; exit 1; }
	fi
	python3 scripts/dspkg-tool.py pack out/pkgsrc/$n out/packages
done
python3 scripts/dspkg-tool.py index out/packages
