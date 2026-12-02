#!/bin/sh
# Puts dspkg (docs/DSPKG.md) into the card's ROOTFS.IMG: the rootfs/ files (/usr/bin/dspkg, /etc/dspkg/sources, the keys in
# rootfs/etc/dspkg/keys/) through scripts/install-rootfs-files.sh, and the signature checker dsverify as /usr/bin/dsverify.
# DSVERIFY is the DSi binary: tools/dsverify from the CI artifact (dsix-dsi-...), or out/tools/dsverify after scripts/build-tools.sh.
# HTTPS also needs a ROM built with BusyBox TLS (wget + ssl_client), so copy the new ROM from the same artifact to the card too.
# Usage: scripts/install-dspkg.sh [-i ROOTFS.IMG] [DSVERIFY]
. "$(dirname "$0")/card.sh"
if [ "$1" = "-i" ]; then IMG="$2"; shift 2; fi
cd "$(dirname "$0")/.."
BIN=${1:-out/tools/dsverify}
[ -f "$BIN" ] || { echo "no dsverify binary at $BIN (give the path to tools/dsverify from the CI artifact)"; exit 1; }
head -c 4 "$BIN" | grep -q bFLT || { echo "$BIN is not a DSi (bFLT) binary"; exit 1; }
ls rootfs/etc/dspkg/keys/*.pub > /dev/null 2>&1 || echo "note: no key in rootfs/etc/dspkg/keys/ yet: dspkg update will refuse every index"
scripts/install-rootfs-files.sh -i "$IMG" || exit 1
scripts/install-session.sh -i "$IMG" || exit 1	# /etc/profile: /usr/local/bin on the PATH
printf 'rm /usr/bin/dsverify\nwrite %s /usr/bin/dsverify\nsif /usr/bin/dsverify mode 0100755\n' "$BIN" | debugfs -w -f - "$IMG" > /dev/null 2>&1
sync
debugfs -R "stat /usr/bin/dsverify" "$IMG" 2>/dev/null | grep -q "Size: $(stat -c %s "$BIN")" || { echo "NOT installed: /usr/bin/dsverify"; exit 1; }
echo "in ROOTFS.IMG: /usr/bin/dsverify"
