# dsget: HTTPS downloads for the DSi

**Status (2026-12-03): works on Jack's DSi XL.** GitHub's certificates pass, connections are reused, and the download host
resumes sessions (github.com does not). With known certificates, `dspkg update` takes 1.0 s for both files (wget: 6.2 s).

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
  -s FILE   keep TLS sessions and checked server certificates in FILE for the next run (it holds secrets)
  -K        check every certificate chain in full, even for a server certificate already checked
  -T SECS   timeout for connecting and for each read (default 30)
  -U AGENT  User-Agent
  -b        benchmark the ciphers and key exchanges on this CPU
```

A file is written as `FILE.part` and renamed when it is complete, so a failed download never leaves a half file under the real name.
The exit status is 0 when every file arrived, 1 otherwise (dsget stops at the first failure).

4. **Known certificates.** A certificate chain check is the slowest part of a new handshake on the DSi (github.com's chain needs
   one P-384 and two P-256 signature checks: about 1.6 s of CPU). With `-s FILE`, dsget also remembers the SHA-256 of each server
   certificate that passed the full check, per host name. When the same host later sends exactly the same certificate, and it
   hasn't expired, the chain is not checked again; the handshake still proves the server holds that certificate's key. A new or
   changed certificate gets the full check. `-K` turns this off. The roots file is then only read when a full check is needed.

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

First console run, 2026-12-03 (DSi XL, phone hotspot, Australia), before known certificates:

| | |
|---|---|
| `dsget -b` | ChaCha20 2032 KB/s, Poly1305 998 KB/s, AES-128-CTR (ct) 486 KB/s, GHASH 633 KB/s, SHA-256 2192 KB/s; X25519 44 ms, P-256 key pair 123 ms, P-384 multiply 540 ms, RSA-2048 public operation 167 ms |
| roots file | 15 roots read in 0.3 s |
| github.com | connect 0.09-0.12 s, new handshake 2.17 s (ECDHE-ECDSA-CHACHA20-POLY1305); never resumed (GitHub resumes with tickets only, which BearSSL lacks) |
| release-assets.githubusercontent.com | new handshake 1.14 s (ECDHE-RSA-CHACHA20-POLY1305), **resumed 0.05 s** on later runs |
| `dspkg update` | first run 4.6 s for both files (INDEX 4.1 s, INDEX.sig 0.5 s on the kept connections); BusyBox wget 6.2 s (3.1 s each) |
| `dspkg -r install doom` | 1.97 MB in about 13 s (~145 KB/s; wget managed 111-136 KB/s) |

With known certificates (same day, second run): github.com handshake **0.58 s** (new session, known certificate, was 2.17 s),
release-assets resumed in 0.05 s, roots file not read; `dspkg update` downloads both files in **1.0 s** in all (INDEX 0.9 s,
INDEX.sig 0.0 s), against 6.2 s with BusyBox wget. The signature check (0.8 s) is now the slowest step of an update.

ChaCha20-Poly1305 runs at about 660 KB/s together, above the Wi-Fi's ~350 KB/s, so the cipher is not the bottleneck. The
github.com handshake is mostly certificate checking, hence the known-certificate cache.
