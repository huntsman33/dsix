# dsget: HTTPS downloads for the DSi

**Status (2026-12-03): built and tested on a PC (against GitHub and local test servers); waiting for the first console test.**

`dsget` is a small downloader in C on [BearSSL](https://bearssl.org/) 0.6. `dspkg` uses it when it is installed, and falls back to
BusyBox `wget` when it is not. It replaces wget for three reasons:

1. **Real certificate checks.** BusyBox's TLS code checks nothing. dsget checks the chain up to one of the roots in
   `/usr/share/dsget/roots.pem`, every signature, the dates and the host name. (dspkg's signed index stays the main guarantee:
   a package is installed only if its SHA-256 matches an index signed with the dsix key.)
2. **Keep-alive.** All the URLs given in one run share connections. A GitHub release download is two requests (github.com
   answers with a redirect to `release-assets.githubusercontent.com`), so `dspkg update` (INDEX and INDEX.sig) was four TLS
   handshakes with wget, and can be two with dsget; an install of several packages downloads them all in one run.
3. **TLS session resumption.** A resumed handshake skips the key exchange and the certificate chain: one round trip less and
   almost no CPU. dsget remembers sessions (`-s FILE`; dspkg uses `/var/lib/dspkg/tls-sessions`) so the next run resumes too,
   if the server agrees. BearSSL resumes by session ID (it has no session tickets), so whether GitHub resumes is to be measured.

```
dsget [options] [-o FILE] URL [[-o FILE] URL]...
  -o FILE   save the next URL as FILE (- = standard output); default: the URL's last part
  -q        quiet: no line per file
  -v        connections, handshakes and timings (-v -v: HTTP headers too)
  -C FILE   trusted root certificates, PEM (default $DSGET_ROOTS, or /usr/share/dsget/roots.pem)
  -s FILE   keep TLS sessions in FILE, so the next run can resume them (it holds secrets)
  -T SECS   timeout for connecting and for each read (default 30)
  -U AGENT  User-Agent
  -b        benchmark the ciphers and key exchanges on this CPU
```

A file is written as `FILE.part` and renamed when it is complete, so a failed download never leaves a half file under the real name.
The exit status is 0 when every file arrived, 1 otherwise (dsget stops at the first failure).

## Pieces

| Where | What |
|---|---|
| `tools/dsget/https.c`, `https.h` | the HTTP/1.1 + TLS client, written to be reused (a Claude API client on the DSi needs the same: POST, headers, chunked replies) |
| `tools/dsget/dsget.c` | the command |
| `tools/dsget/bearssl/` | BearSSL 0.6, MIT: only the files dsget links, unchanged (see its README) |
| `rootfs/usr/share/dsget/roots.pem` | the trusted roots; `scripts/make-dsget-roots.sh` rebuilds it from Mozilla's list |
| `scripts/build-tools.sh` | builds `dsget` with the DSi compiler (gcc 4.0.4, `-std=gnu99`, 32 KB stack) and installs it as `/usr/bin/dsget` |
| `scripts/install-dspkg.sh` | puts `dsget` (from the folder `dsverify` is in) and the roots file into a card's `ROOTFS.IMG` |

## TLS choices

- TLS 1.2 only (BearSSL has no 1.3), ECDHE key exchange only (forward secrecy), AEAD ciphers only.
- Suite order: ChaCha20-Poly1305 first (fast in software and constant-time on a CPU without AES instructions), then AES-GCM
  (constant-time `aes_ct`). The server picks; `dsget -v` shows what it picked.
- Curves: X25519, P-256, P-384, P-521 (BearSSL `ec_all_m31`); RSA and ECDSA certificates; SHA-256/384/512.
- Clock: certificates are checked as of the current time, or of the build time if the DSi's clock is behind it (a clock left at
  2000 can then still reject expired certificates, and doesn't fail every handshake).
- Randomness: `/dev/urandom` (and BearSSL's own read of it).

### The roots

15 roots, picked by name from Mozilla's list (Ubuntu's `ca-certificates`): USERTrust ECC/RSA and Sectigo E46/R46 (github.com),
DigiCert Global G2/G3 and TLS G5 (GitHub's download hosts and many others), ISRG X1/X2 (Let's Encrypt), GTS R1/R3/R4 (Google
Trust Services), Amazon Root CA 1 and 3. Kept short because `/usr/share/dsget/roots.pem` is read on every run and every root is
one more party that can vouch for any site. If a site fails with "not signed by a trusted root", add its root's PEM block to the
file, or rebuild it with a longer list in `scripts/make-dsget-roots.sh`. The cloud sandbox reaches GitHub only through a proxy, so
GitHub's real chains were not seen while writing this: the first console run confirms them.

## Memory and size

One connection is about 25 KB (a 16.7 KB TLS record buffer, BearSSL's contexts, a 4 KB read buffer); dsget keeps at most four.
The roots take about 15 KB once read. The program is about 200 KB of code (most of it BearSSL), loaded into RAM while it runs.

## Measuring on the console

```
dsget -b                                     # cipher speeds and key exchange times on the 134 MHz ARM9
dsget -v -s /tmp/s -o /tmp/i https://github.com/huntsman33/dsix/releases/download/packages/INDEX -o /tmp/s1 https://github.com/huntsman33/dsix/releases/download/packages/INDEX.sig
dsget -v -s /tmp/s -o /tmp/i https://github.com/huntsman33/dsix/releases/download/packages/INDEX
DSPKG_VERBOSE=1 dspkg update                 # dspkg with dsget's timings
DSPKG_WGET=1 dspkg update                    # the same with BusyBox wget, to compare
```

`-v` prints, per connection, the TCP connect time, the TLS handshake time and whether the session was new or resumed, and at
the end how many connections were reused.

## Results

(to fill in from the first console test)
