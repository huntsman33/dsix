#!/bin/sh
# The whole build without an SD card in the PC: what GitHub Actions runs, and what a Linux or WSL2 PC with Docker can run too.
# Usage: scripts/ci-build.sh dsi TAG    the DSi-mode system: ROMs, ROOTFS.IMG and DSILOG.TXT in out/artifact/dsi/
#        scripts/ci-build.sh ds  TAG    stock upstream DSLinux for melonDS DS mode (no dumps needed): out/artifact/ds/
# Prerequisites: Docker, and on the host: git curl make gcc g++ python3 e2fsprogs fakeroot ncurses-bin ncurses-term dosfstools mtools.
# scripts/fetch-deps.sh must have run (with --no-patches for "ds").
set -e
. "$(dirname "$0")/env.sh"
cd "$DSIX_ROOT"
MODE="$1"; TAG="${2:-local}"
[ "$MODE" = dsi ] || [ "$MODE" = ds ] || { echo "usage: $0 dsi|ds TAG"; exit 1; }
mkdir -p out/logs
step() { echo; echo "== $*"; }
run_logged() {	# log-name command: run in the container, show the end of the log on failure
	L=out/logs/$1.log; shift
	scripts/in-container.sh "$*" > "$L" 2>&1 || {
		echo "FAILED. First errors in $L:"; grep -n -m 15 -E ": error|Error [0-9]|undefined reference|No such file|command not found" "$L"
		echo "Last lines:"; tail -60 "$L"; exit 1; }
}

if ! docker image inspect "$DOCKER_IMAGE" > /dev/null 2>&1; then
	step "build image $DOCKER_IMAGE"
	docker build -q -t "$DOCKER_IMAGE" scripts/
fi

step "prepare tree"
scripts/prepare-tree.sh "$DSLINUX_TREE"

if [ "$MODE" = ds ]; then
	step "configure and build stock DSLinux (Nintendo/DLDI)"
	run_logged ds-config 'cd /work && yes "" | make config'
	run_logged ds-dep 'cd /work && make dep'
	run_logged ds-build 'cd /work && make'
	A=out/artifact/ds
	rm -rf $A; mkdir -p $A
	cp "$DSLINUX_TREE/images/dslinux.nds" $A/dslinux-ds-$TAG.nds
	# userland on an unpartitioned FAT32 image for melonDS DLDI "image" mode (folder mode does not work with this build)
	rm -rf out/ds-userland; mkdir -p out/ds-userland
	tar -xzf "$DSLINUX_TREE/images/dslinux-dldi.tgz" -C out/ds-userland
	rm -f $A/dldi.img
	mkfs.fat -F 32 -s 4 -C $A/dldi.img 262144 > /dev/null
	MTOOLS_SKIP_CHECK=1 mcopy -i $A/dldi.img -s -p out/ds-userland/linux ::/
	cp out/logs/ds-build.log $A/
	step "done: $A"; ls -la $A
	exit 0
fi

step "configure (Nintendo/DSI product)"
run_logged dsi-config 'cd /work && (printf "DSI\n\n\ny\n"; yes "") | make config'
run_logged dsi-dep 'cd /work && make dep'
step "first build (kernel, uClibc, userland)"
run_logged dsi-build1 'cd /work && make'
step "BusyBox 1.36.1 (needs the uClibc from the first build)"
scripts/build-busybox.sh > out/logs/busybox.log 2>&1 || { tail -40 out/logs/busybox.log; exit 1; }
step "second build (ROM with BusyBox as /bin/bb)"
run_logged dsi-build 'cd /work && make'
# the top-level make carries on after a program fails and packages the old binary: treat compile errors as failures
if grep -n ": error:\|undefined reference" out/logs/dsi-build.log | grep -v "roach" | head -5 | grep .; then
	echo "BUILD HAD ERRORS (above)"; exit 1
fi

step "package DSi-mode ROMs"
scripts/make-variants.sh > out/logs/variants.log 2>&1 || { tail -20 out/logs/variants.log; exit 1; }
APPFLAGS=1 TAG=$TAG scripts/make-dsimode.sh > out/logs/package.log 2>&1 || { tail -20 out/logs/package.log; exit 1; }
ROM=out/dsi-mode/dslinux-dsimode-$TAG-uc3.nds
[ -f "$ROM" ] || { echo "no $ROM"; cat out/logs/package.log; exit 1; }
cat out/logs/package.log

step "4 MiB ROM ceiling"
OFF=$("$NDSTOOL" -i "$ROM" | grep "DSi9 ROM offset" | awk '{print $NF}')
LEFT=$(( 0x400000 - OFF ))
echo "ARM9 part ends at $OFF, $((LEFT / 1024)) KB left below 4 MiB"
[ $LEFT -gt 0 ] || { echo "TOO BIG"; exit 1; }

step "ROOTFS.IMG and DSILOG.TXT"
A=out/artifact/dsi
rm -rf $A; mkdir -p $A/linux
IMG=$A/linux/ROOTFS.IMG
scripts/make-rootimg.sh 512 "$IMG"
scripts/make-logfile.sh $A/linux/DSILOG.TXT
export IMG
scripts/install-apps.sh -i "$IMG"
scripts/install-session.sh -i "$IMG"
scripts/install-rootfs-files.sh -i "$IMG"
scripts/build-tools.sh -i "$IMG"
step "dspkg packages (out/packages; signed and published by the workflow's packages job)"
scripts/build-packages.sh > out/logs/packages.log 2>&1 || { tail -30 out/logs/packages.log; exit 1; }
cat out/logs/packages.log
scripts/fix-stacks.sh -i "$IMG"
scripts/install-terminfo.sh -i "$IMG"
scripts/set-timezone.sh -i "$IMG" --if-missing
scripts/rootfs-check.sh "$IMG"

cp "$ROM" $A/
cp out/dsi-mode/dslinux-dsimode-$TAG-uc2.nds $A/ 2>/dev/null || true
cp out/logs/dsi-build.log $A/build.log
mkdir -p $A/tools $A/packages
cp out/tools/dsverify out/tools/dsget $A/tools/	# for scripts/install-dspkg.sh on a card that keeps its own ROOTFS.IMG
cp out/packages/* $A/packages/

step "dsisd.img (SD card image for melonDS DSi mode: MBR, FAT32 with 32 KiB clusters, the same linux/ folder)"
scripts/make-sd-image.sh $A/dsisd.img 2200 $A
( cd $A && sha256sum *.nds linux/* dsisd.img > SHA256SUMS )
step "done: $A"; ls -la $A $A/linux
