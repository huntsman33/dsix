#!/bin/sh
# Puts a Claude API key into the card's ROOTFS.IMG as /var/lib/claude/api-key (owned by root, mode 0600, in a folder of mode
# 0700), where the Claude CLI reads it (docs/CLAUDE-CLI.md, "The API key"). The key is typed (not shown) or read from a file; it
# never goes into the repository, the ROM or the shell history. Run it with the card in the PC, DSi off.
# Usage: scripts/install-claude-key.sh [-i ROOTFS.IMG] [KEY-FILE]      (WSL: CARD=/mnt/e sudo -E scripts/install-claude-key.sh)
. "$(dirname "$0")/card.sh"
if [ "$1" = "-i" ]; then IMG="$2"; shift 2; fi
cd "$(dirname "$0")/.."
[ -f "$IMG" ] || { echo "no image: $IMG (card not mounted? WSL: CARD=/mnt/e)"; exit 1; }
command -v debugfs > /dev/null || { echo "needs debugfs (sudo apt install e2fsprogs)"; exit 1; }
umask 077
TMP=$(mktemp)
trap 'rm -f "$TMP"' EXIT INT TERM
if [ -n "$1" ]; then
	tr -d ' \r\n\t' < "$1" > "$TMP"
else
	printf 'Paste the API key (it is not shown), then press Enter: '
	stty -echo 2>/dev/null
	IFS= read -r KEY
	stty echo 2>/dev/null
	echo
	printf '%s' "$KEY" | tr -d ' \r\n\t' > "$TMP"
	KEY=
fi
case "$(head -c 7 "$TMP")" in
sk-ant-) ;;
*) echo "that does not look like an Anthropic API key (they start with sk-ant-): nothing written"; exit 1 ;;
esac
echo >> "$TMP"
scripts/rootfs-check.sh "$IMG" > /dev/null || { echo "image has errors: scripts/rootfs-check.sh -y first"; exit 1; }
{
	img_mkdir /var /var/lib /var/lib/claude
	printf 'sif /var/lib/claude mode 040700\nsif /var/lib/claude uid 0\nsif /var/lib/claude gid 0\n'
	printf 'rm /var/lib/claude/api-key\nwrite %s /var/lib/claude/api-key\n' "$TMP"
	printf 'sif /var/lib/claude/api-key mode 0100600\nsif /var/lib/claude/api-key uid 0\nsif /var/lib/claude/api-key gid 0\n'
} | debugfs -w -f - "$IMG" > /dev/null 2>&1
sync
if debugfs -R "stat /var/lib/claude/api-key" "$IMG" 2>/dev/null | grep -q "Mode:  0600"; then
	echo "in ROOTFS.IMG: /var/lib/claude/api-key (root only, mode 0600)"
else
	echo "NOT installed: /var/lib/claude/api-key"
	exit 1
fi
