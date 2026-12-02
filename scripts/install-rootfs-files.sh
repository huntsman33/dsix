#!/bin/sh
# Writes the plain files under rootfs/ (shell tools such as /usr/bin/speedtest) into the card's ROOTFS.IMG at the same paths.
# Files whose mode has the execute bit get mode 0755, the rest 0644. Missing directories are made (mode 0755).
# Usage: scripts/install-rootfs-files.sh [-i ROOTFS.IMG]     (card in the PC; ci-build.sh runs it)
. "$(dirname "$0")/card.sh"
if [ "$1" = "-i" ]; then IMG="$2"; shift 2; fi
cd "$(dirname "$0")/.."
[ -f "$IMG" ] || { echo "no image: $IMG (card not mounted?)"; exit 1; }
scripts/rootfs-check.sh "$IMG" > /dev/null || { echo "image has errors: scripts/rootfs-check.sh -y first"; exit 1; }
CMDS=$(mktemp)
FILES=$(cd rootfs && find . -type f | sed 's:^\./:/:' | sort)
DIRS=$(cd rootfs && find . -mindepth 1 -type d | sed 's:^\./:/:' | sort)
img_mkdir $DIRS >> "$CMDS"	# only the missing ones (card.sh: mkdir on an existing directory leaves an orphan)
for f in $FILES; do
	if [ -x "rootfs$f" ]; then m=0100755; else m=0100644; fi
	printf 'rm %s\nwrite rootfs%s %s\nsif %s mode %s\n' "$f" "$f" "$f" "$f" $m >> "$CMDS"
done
debugfs -w -f "$CMDS" "$IMG" > /dev/null 2>&1
rm -f "$CMDS"
sync
for f in $FILES; do
	debugfs -R "stat $f" "$IMG" 2>/dev/null | grep -q "Size: $(stat -c %s "rootfs$f")" || { echo "NOT installed: $f"; exit 1; }
done
echo "in ROOTFS.IMG:" $FILES
