#!/bin/sh
# Re-pack the built DSLinux (DSI product) into ROMs whose header marks them as DSi programs, using BlocksDS's ndstool
# (the 2008 ndstool in the DSLinux toolchain cannot write DSi headers). Loaders start unit code 2/3 ROMs in DSi mode,
# which is what gives the program 16 MB of real RAM and an unlocked SD controller; a plain DS header gets DS mode.
# APPFLAGS (hex byte, default 1) is the DSi header app-flags byte; bit 0 puts the touch/sound chip in DSi mode (DS-style touch
# then stops working), so the DSLinux ARM7 needs APPFLAGS=0.
# Output: out/dsi-mode/dslinux-dsimode-<TAG>-uc3.nds (DSi only) and -uc2.nds (DS or DSi; choose DSi mode in the loader).
set -e
. "$(dirname "$0")/env.sh"
cd "$DSIX_ROOT"
NT=$NDSTOOL
[ -x "$NT" ] || { echo "no BlocksDS ndstool at $NT: run scripts/fetch-deps.sh"; exit 1; }
OUT=out/dsi-mode
T=$(mktemp -d)
mkdir -p $OUT
scripts/in-container.sh "mkdir -p /out/dsi-mode/.build/tmp && cd /out/dsi-mode/.build/tmp && ndstool -x /work/images/dslinux.nds -9 arm9.bin -7 arm7.bin >/dev/null"
scripts/dsi-elf.sh >/dev/null
for UC in 3 2; do
  $NT -c $OUT/dslinux-dsimode-${TAG:-b}-uc$UC.nds -9 $OUT/.build/elf/arm9.elf -7 $OUT/.build/elf/arm7.elf \
      -b "$DSLINUX_TREE/vendors/Nintendo/common/tux.bmp" "DSLinux;Port of Linux;to the DSi" -uc $UC -p ${APPFLAGS:-1}
done
for f in $OUT/*.nds; do echo $f; $NT -i $f | grep -E 'Unit code|TWL flags|ROM header size|DSi9|title ID'; done
sha256sum $OUT/*.nds | cut -c1-16,65-
