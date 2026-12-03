#!/bin/sh
# Writes rootfs/usr/share/dsget/roots.pem: the root certificates dsget (tools/dsget, docs/DSGET.md) trusts, picked by name from
# Mozilla's list as the PC's ca-certificates package ships it (/usr/share/ca-certificates/mozilla, or give another folder).
# Kept short on purpose: the file is read on every dsget run, and every root is one more key that can vouch for a site.
# Usage: scripts/make-dsget-roots.sh [MOZILLA-CERT-DIR]
set -e
cd "$(dirname "$0")/.."
SRC=${1:-/usr/share/ca-certificates/mozilla}
OUT=rootfs/usr/share/dsget/roots.pem
# github.com (Sectigo / USERTrust), its download hosts (DigiCert), Let's Encrypt (ISRG), Google Trust Services (Google; also
# Anthropic's API), Amazon (AWS and CloudFront hosts)
ROOTS="USERTrust_ECC_Certification_Authority USERTrust_RSA_Certification_Authority
Sectigo_Public_Server_Authentication_Root_E46 Sectigo_Public_Server_Authentication_Root_R46
DigiCert_Global_Root_G2 DigiCert_Global_Root_G3 DigiCert_TLS_ECC_P384_Root_G5 DigiCert_TLS_RSA4096_Root_G5
ISRG_Root_X1 ISRG_Root_X2 GTS_Root_R1 GTS_Root_R3 GTS_Root_R4 Amazon_Root_CA_1 Amazon_Root_CA_3"
mkdir -p "$(dirname "$OUT")"
{
	echo "# Trusted root certificates for dsget (docs/DSGET.md), from Mozilla's list ($(dpkg-query -W -f '${Package} ${Version}' ca-certificates 2>/dev/null || echo "$SRC"))."
	echo "# Made by scripts/make-dsget-roots.sh. Add a site's root by appending its PEM block; dsget -C FILE uses another file."
	for r in $ROOTS; do
		f=$SRC/$r.crt
		[ -f "$f" ] || { echo "missing $f" >&2; exit 1; }
		echo
		echo "# $r"
		echo "# $(openssl x509 -in "$f" -noout -fingerprint -sha256 | sed 's/^sha256 Fingerprint=/SHA-256 /I'), until $(openssl x509 -in "$f" -noout -enddate | cut -d= -f2)"
		openssl x509 -in "$f" -outform PEM
	done
} > "$OUT.new"
mv "$OUT.new" "$OUT"
echo "$OUT: $(grep -c 'BEGIN CERT' "$OUT") roots, $(wc -c < "$OUT") bytes"
