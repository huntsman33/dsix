#!/bin/sh
# Fetch everything the build needs that is not in this repo, each checked against a pinned commit or checksum:
#   1. upstream DSLinux (ipwndev/DSLinux at UPSTREAM_COMMIT) into $DSLINUX_TREE, with patches/ applied in order (git am)
#   2. the prebuilt 2008 DSLinux toolchain (i686, gcc 4.0.4) into $THIRD_PARTY/toolchain
#   3. the BusyBox 1.36.1 release tarball (scripts/build-busybox.sh)
#   4. BlocksDS ndstool, built from source for the host (DSi headers; the 2008 ndstool cannot write them)
# Usage: scripts/fetch-deps.sh [--no-patches] [--force-tree]
#   --no-patches   stock upstream tree (for the DS-mode control build)
#   --force-tree   delete and re-create $DSLINUX_TREE even if it has local changes (CI only: it destroys work in the tree)
# Safe to repeat: finished steps are skipped.
set -e
. "$(dirname "$0")/env.sh"
cd "$DSIX_ROOT"

UPSTREAM_URL=https://github.com/ipwndev/DSLinux.git
UPSTREAM_COMMIT=74f4eda53860ca989335ad441bbf098b6dd6835b
# dslinux.org is not always reachable (GitHub's runners time out on it), so the toolchain has mirrors, tried in order. Set TOOLCHAIN_URL
# to use your own copy first (a release asset, for example). The checksum check below applies whatever the source.
TC_PATH=dslinux.org/toolchain/dslinux-toolchain-2008-01-24-i686.tbz
TOOLCHAIN_URLS="${TOOLCHAIN_URL:+$TOOLCHAIN_URL }https://$TC_PATH http://$TC_PATH https://web.archive.org/web/2025id_/https://$TC_PATH https://web.archive.org/web/2020id_/http://$TC_PATH"
# Full checksum first seen by CI on 2026-11-30 (from dslinux.org); it matches the ends DSiLinux recorded (40e938b5...3aed).
TOOLCHAIN_SHA256="${TOOLCHAIN_SHA256:-40e938b51fed9705308c9d71f8854d51de89c1972295cd89ae8e5e128f933aed}"
TOOLCHAIN_SHA256_HEAD=40e938b5
TOOLCHAIN_SHA256_TAIL=3aed
BUSYBOX_URL=https://busybox.net/downloads/busybox-1.36.1.tar.bz2
BUSYBOX_SHA256=b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314
NDSTOOL_URL=https://github.com/blocksds/ndstool.git
# pinned to the commit CI first built on 2026-11-30
NDSTOOL_REF="${NDSTOOL_REF:-9435e06a4678abb88da3740c543c83482d16186c}"

PATCHES=yes; FORCE=no
for a in "$@"; do
	case "$a" in
	--no-patches) PATCHES=no ;;
	--force-tree) FORCE=yes ;;
	*) echo "unknown option $a"; exit 1 ;;
	esac
done

mkdir -p "$THIRD_PARTY"

fetch() {	# output url... : the first url that works
	_out=$1; shift
	[ -s "$_out" ] && return 0
	for _u in "$@"; do
		echo "downloading $_u"
		if curl -fL --connect-timeout 20 --retry 2 --retry-delay 5 -o "$_out.part" "$_u"; then
			mv "$_out.part" "$_out"; return 0
		fi
		rm -f "$_out.part"
	done
	echo "could not download $(basename "$_out") from any source"; return 1
}

# --- 1. upstream tree + patches -------------------------------------------------------------------------------------------
if [ "$PATCHES" = yes ]; then
	WANT=$(cat patches/*.patch | sha256sum | cut -c1-16)
else
	WANT=stock
fi
STAMP="$DSLINUX_TREE/.dsix-tree"
if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$UPSTREAM_COMMIT $WANT" ]; then
	echo "tree up to date: $DSLINUX_TREE ($WANT)"
else
	if [ -d "$DSLINUX_TREE" ]; then
		if [ "$FORCE" != yes ]; then
			echo "$DSLINUX_TREE exists but does not match patches/ (stamp: $(cat "$STAMP" 2>/dev/null || echo none))."
			echo "Export your work in it first (git format-patch), then re-run with --force-tree to rebuild it."
			exit 1
		fi
		rm -rf "$DSLINUX_TREE"
	fi
	echo "fetching upstream DSLinux $UPSTREAM_COMMIT"
	git init -q "$DSLINUX_TREE"
	git -C "$DSLINUX_TREE" fetch -q --depth 1 "$UPSTREAM_URL" "$UPSTREAM_COMMIT"
	git -C "$DSLINUX_TREE" checkout -q -b upstream FETCH_HEAD
	if [ "$PATCHES" = yes ]; then
		echo "applying $(ls patches/*.patch | wc -l) patches"
		git -C "$DSLINUX_TREE" checkout -q -b dsi
		git -C "$DSLINUX_TREE" -c user.name=dsix -c user.email=dsix@invalid am -q --keep-cr "$DSIX_ROOT"/patches/*.patch
	fi
	# git gives checked-out files arbitrary relative mtimes. When t1.y or t2.l comes out newer than its checked-in output,
	# make re-runs bison/flex, and the regenerated parser fails to link in viewml (undefined yylex / yyjscriptlval):
	# the DS build failed this way at random. Mark the checked-in outputs as newest so they are always used.
	JS="$DSLINUX_TREE/user/pixil/packages/viewml/viewml/jscript"
	[ -d "$JS" ] && touch -c "$JS"/t1.c "$JS"/t1.h "$JS"/t2.c 2>/dev/null
	echo "$UPSTREAM_COMMIT $WANT" > "$STAMP"
	# the stamp must not be packaged or committed
	echo ".dsix-tree" >> "$DSLINUX_TREE/.git/info/exclude"
fi

# --- 2. toolchain ---------------------------------------------------------------------------------------------------------
TC_TBZ="$THIRD_PARTY/dslinux-toolchain-2008-01-24-i686.tbz"
fetch "$TC_TBZ" $TOOLCHAIN_URLS
SUM=$(sha256sum "$TC_TBZ" | cut -d' ' -f1)
echo "toolchain sha256 $SUM"
if [ -n "$TOOLCHAIN_SHA256" ]; then
	[ "$SUM" = "$TOOLCHAIN_SHA256" ] || { echo "toolchain checksum mismatch (want $TOOLCHAIN_SHA256)"; exit 1; }
else
	case "$SUM" in
	$TOOLCHAIN_SHA256_HEAD*$TOOLCHAIN_SHA256_TAIL) ;;
	*) echo "toolchain checksum does not match the recorded ends $TOOLCHAIN_SHA256_HEAD...$TOOLCHAIN_SHA256_TAIL"; exit 1 ;;
	esac
fi
if [ -z "$(find "$THIRD_PARTY/toolchain" -path '*/bin/arm-linux-elf-gcc' 2>/dev/null | head -1)" ]; then
	mkdir -p "$THIRD_PARTY/toolchain"
	tar -xjf "$TC_TBZ" -C "$THIRD_PARTY/toolchain"
fi
TC=$(find "$THIRD_PARTY/toolchain" -path '*/bin/arm-linux-elf-gcc' | head -1)
echo "toolchain: $(dirname "$(dirname "$TC")")"

# --- 3. BusyBox -----------------------------------------------------------------------------------------------------------
fetch "$BUSYBOX_TAR" "$BUSYBOX_URL" "https://web.archive.org/web/2025id_/$BUSYBOX_URL"
[ "$(sha256sum "$BUSYBOX_TAR" | cut -d' ' -f1)" = "$BUSYBOX_SHA256" ] || { echo "BusyBox checksum mismatch"; exit 1; }
echo "busybox: $BUSYBOX_TAR (checksum ok)"

# --- 4. ndstool -----------------------------------------------------------------------------------------------------------
if [ ! -x "$NDSTOOL" ]; then
	D="$THIRD_PARTY/ndstool-src"
	rm -rf "$D"
	git clone -q "$NDSTOOL_URL" "$D"
	git -C "$D" checkout -q "$NDSTOOL_REF"
	echo "ndstool source: $(git -C "$D" rev-parse HEAD)"
	make -C "$D" -j"$(nproc)" > "$THIRD_PARTY/ndstool-build.log" 2>&1 || { tail -30 "$THIRD_PARTY/ndstool-build.log"; exit 1; }
	BIN=$(find "$D" -type f -name ndstool -perm -u+x | head -1)
	[ -n "$BIN" ] || { echo "ndstool binary not found after the build"; exit 1; }
	mkdir -p "$(dirname "$NDSTOOL")"
	cp "$BIN" "$NDSTOOL"
fi
echo "ndstool: $NDSTOOL"
