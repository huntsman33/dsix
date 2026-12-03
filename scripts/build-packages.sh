#!/bin/sh
# Builds the dspkg packages in packages/*/ (docs/DSPKG.md) into out/packages/: NAME_VERSION.dspkg and an INDEX.
# A package folder holds CONTROL, and either its files under root/ or a "build" script that the build container runs (sourced, in a
# copy of the folder, with $CC, $CFLAGS and $LDFLAGS for DSi flat binaries) to fill root/. An optional "fetch" script runs first,
# on the host, for downloads.
# A folder with a "build-modern" script instead is built with the modern toolchain (docs/TOOLCHAIN.md), on the host, with --modern:
# it is sourced with $CC / $CXX (dsix-gcc / dsix-g++, flat binaries), $CFLAGS, $TARGET and $DSIX_ROOT; those go to out/packages-modern/.
# The INDEX is signed when $DSPKG_SIGNING_KEY holds the key (the GitHub workflow), else left unsigned (sign it with dspkg-tool.py).
# Needs the first DSLinux build (uClibc), like scripts/build-tools.sh; --modern needs scripts/modern/build-toolchain.sh instead.
# Usage: scripts/build-packages.sh [--modern] [NAME...]
set -e
. "$(dirname "$0")/env.sh"
cd "$DSIX_ROOT"
MODERN=no
[ "$1" = --modern ] && { MODERN=yes; shift; }
NAMES="$*"
if [ -z "$NAMES" ]; then
	for d in packages/*/; do
		n=$(basename "$d")
		K=no; [ -f "$d/build-modern" ] && K=yes
		if [ $K = $MODERN ]; then NAMES="$NAMES $n"; fi
	done
fi
OUTDIR=out/packages
if [ $MODERN = yes ]; then
	OUTDIR=out/packages-modern
	TC=${MODERN_TC:-$DSIX_ROOT/work/modern/toolchain}
	[ -x "$TC/bin/dsix-gcc" ] || { echo "no modern toolchain in $TC: run scripts/modern/build-toolchain.sh"; exit 1; }
	export PATH="$TC/bin:$PATH" CC=dsix-gcc CFLAGS="-O2" TARGET=arm-dsix-uclinux-uclibcgnueabi DSIX_ROOT
	CXX=; [ -x "$TC/bin/dsix-g++" ] && CXX=dsix-g++
	export CXX
fi
rm -rf out/pkgsrc $OUTDIR
mkdir -p out/pkgsrc $OUTDIR
for n in $NAMES; do
	[ -f packages/$n/CONTROL ] || { echo "packages/$n: no CONTROL"; exit 1; }
	cp -a packages/$n out/pkgsrc/$n
	if [ -f packages/$n/fetch ]; then	# downloads, on the host (the container has no network)
		( cd out/pkgsrc/$n && DSIX_ROOT="$DSIX_ROOT" . ./fetch ) || { echo "packages/$n: fetch failed"; exit 1; }
	fi
	if [ -f packages/$n/build-modern ]; then
		[ $MODERN = yes ] || { echo "packages/$n: needs the modern toolchain (--modern)"; exit 1; }
		( cd out/pkgsrc/$n && . ./build-modern ) || { echo "packages/$n: build failed"; exit 1; }
		find out/pkgsrc/$n/root -name "*.gdb" -delete	# elf2flt's ELF copies, for debugging on the PC only
	elif [ -f packages/$n/build ]; then
		scripts/in-container.sh 'set -e; export ROOTDIR=/work CONFIG_LIBCDIR=uClibc CONFIG_DEFAULTS_LIBC_UCLIBC=y
CC="/work/tools/ucfront-gcc arm-linux-elf-gcc"
CFLAGS="-O2 -fomit-frame-pointer -fno-common -mswp-byte-writes -DCONFIG_NDS_ROM8BIT -mcpu=arm946e-s -mfpu=fpe3 -DEMBED -D__PIC__ -fpic -msingle-pic-base -Dlinux -D__linux__ -Dunix -D__uClinux__"
LDFLAGS="-O2 -mcpu=arm946e-s -mfpu=fpe3 -D__PIC__ -fpic -msingle-pic-base"
cd /out/pkgsrc/'"$n"' && . ./build' || { echo "packages/$n: build failed"; exit 1; }
	fi
	python3 scripts/dspkg-tool.py pack out/pkgsrc/$n $OUTDIR
done
python3 scripts/dspkg-tool.py index $OUTDIR
