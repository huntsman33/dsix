#!/bin/sh
# Puts dspkg (docs/DSPKG.md) into the card's ROOTFS.IMG: the rootfs/ files (/usr/bin/dspkg, /etc/dspkg/sources, the keys in
# rootfs/etc/dspkg/keys/, dsget's roots in /usr/share/dsget/) through scripts/install-rootfs-files.sh, the signature checker
# dsverify as /usr/bin/dsverify and the HTTPS downloader dsget (docs/DSGET.md) as /usr/bin/dsget.
# DSVERIFY is the DSi binary: tools/dsverify from the CI artifact (dsix-dsi-...), or out/tools/dsverify after scripts/build-tools.sh;
# dsget is taken from the same folder. Without dsget, dspkg falls back to BusyBox wget (which needs a ROM built with BusyBox TLS).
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
GET=$(dirname "$BIN")/dsget
LIST="$BIN:/usr/bin/dsverify"
if [ -f "$GET" ] && head -c 4 "$GET" | grep -q bFLT; then
	LIST="$LIST $GET:/usr/bin/dsget"
else
	echo "note: no DSi dsget next to $BIN: dspkg will use BusyBox wget"
fi
for p in $LIST; do
	printf 'rm %s\nwrite %s %s\nsif %s mode 0100755\n' "${p#*:}" "${p%%:*}" "${p#*:}" "${p#*:}"
done | debugfs -w -f - "$IMG" > /dev/null 2>&1
sync
for p in $LIST; do
	debugfs -R "stat ${p#*:}" "$IMG" 2>/dev/null | grep -q "Size: $(stat -c %s "${p%%:*}")" || { echo "NOT installed: ${p#*:}"; exit 1; }
	echo "in ROOTFS.IMG: ${p#*:}"
done
