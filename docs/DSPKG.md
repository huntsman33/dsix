# dspkg: the DSi package manager

**Status (2026-12-02): works on Jack's DSi XL.** `dspkg update` (HTTPS from GitHub, signature checked), `dspkg install hello`,
`hello` and `dspkg remove hello` (nothing left behind) all passed on the console. Console fixes found on the way: BusyBox TLS needs
`-mstructure-size-boundary=8` (scripts/bb-cc.sh), hush on NOMMU refuses `local` in re-run subshells, `/` is the read-only ROM
(ROOTFS.IMG is at `/media/linux`, `/usr` links into it), and `/etc/profile` now puts `/usr/local/bin` on the PATH.

```
dspkg update             fetch the package lists (signature checked)
dspkg list [installed]   available (or installed) packages
dspkg search WORD        packages whose name or description has WORD
dspkg info NAME          details of a package
dspkg install NAME...    download, check and install (with dependencies)
dspkg remove NAME...     remove every file a package installed
dspkg upgrade            install newer versions of installed packages
dspkg files NAME         the files a package installed
options: -f force (disk/RAM checks, conflicts, dependents)   -r reinstall
```

## Pieces

| Where | What |
|---|---|
| `rootfs/usr/bin/dspkg` | the client, a BusyBox `hush` script (`dsget` or `wget`, `tar`, `sha256sum`, `awk`) |
| `tools/dsget/` | `dsget`, the HTTPS downloader on BearSSL ([DSGET.md](DSGET.md)) |
| `tools/dsverify/` | `dsverify`, the Ed25519 signature check in C: Monocypher 4.0.3 (CC0 / BSD-2, `LICENSE.monocypher`) plus SHA-512. `dsverify -t` runs the RFC 8032 test vectors and prints how long one check takes |
| `rootfs/etc/dspkg/sources` | where packages come from |
| `rootfs/etc/dspkg/keys/NAME.pub` | the public keys indexes must be signed with (64 hex digits) |
| `scripts/dspkg-tool.py` | host side, Python 3 + the `openssl` command: `keygen`, `pack`, `index`, `sign`, `verify`, `serve` |
| `packages/NAME/` | package sources: `CONTROL`, and files under `root/` or a `build` script (see `packages/hello/`) |
| `scripts/build-packages.sh` | builds every package with the DSi compiler into `out/packages/` (CI runs it) |
| `scripts/install-dspkg.sh` | writes dspkg, its keys, `dsverify`, `dsget` and dsget's roots into a card's `ROOTFS.IMG` |
| `.github/workflows/build.yml`, job `packages` | signs the CI-built packages and uploads them to the `packages` release |

## Where packages come from, and why they can be trusted

`/etc/dspkg/sources` has one line per source: `NAME URL KEY`. The default is the `packages` release of this repository:
`https://github.com/huntsman33/dsix/releases/download/packages`. A PC on the same network can serve the same files over plain HTTP
(`python3 scripts/dspkg-tool.py serve out/packages`). The first source that lists a package wins.

GitHub is HTTPS only, so the ROM's BusyBox is built with its own TLS code (`CONFIG_FEATURE_WGET_HTTPS`, and the `ssl_client`
applet that wget runs on a NOMMU system). That code **does not check certificates**, so HTTPS here only hides the traffic.
The trust comes from signatures instead:

1. `dspkg update` downloads `INDEX` and `INDEX.sig`, and keeps the index only if `dsverify` finds a good Ed25519 signature by
   `/etc/dspkg/keys/KEY.pub`. The secret key never leaves the PC (or the GitHub secret).
2. The index carries a `serial` (the Unix time it was made). An index older than the one already kept is refused, so an attacker
   can't replay an old index with old, buggy packages.
3. Every package must have the SHA-256 the signed index gives for it, or it is deleted unopened.
4. Before unpacking, every path in the package must be under `usr/local/` or `opt/`, without `..`; symbolic links may only point
   inside their own directory; hard links and device files are refused.

`dsget` ([DSGET.md](DSGET.md)), a small downloader on BearSSL, now does check certificates (against the roots in
`/usr/share/dsget/roots.pem`), keeps connections alive across the files of one run and resumes TLS sessions. dspkg uses it when
`/usr/bin/dsget` exists (`DSPKG_WGET=1` forces wget, `DSPKG_VERBOSE=1` shows dsget's timings). The signature checks above stay
exactly as they are: a valid certificate only says the file came from GitHub, the signature says it came from the dsix key.

## Formats

**Package** `NAME_VERSION.dspkg`: a `.tar.gz` with a top-level `CONTROL` file and the files at their place below `/`:

```
CONTROL
usr/local/bin/hello
usr/local/share/hello/README
```

`CONTROL` is `Key: value` lines: `Name` (lower-case letters, digits, `.`, `-`), `Version` (letters, digits, `.`, `-`; no other
characters, because GitHub renames release assets that have them), `Depends` (comma-separated names, may be empty) and
`Description` (one line). Programs are flat binaries (`-Wl,-elf2flt`), built with the same compiler options as `scripts/build-tools.sh`.

**Index** `INDEX`: text, one package per line:

```
dspkg-index 1
serial 1796220327
date 2026-12-02T14:05:27Z
pkg NAME VERSION SIZE SHA256 INSTALLED-KB RAM-KB DEPENDS DESCRIPTION...
```

`SIZE` is the `.dspkg` file in bytes. `RAM-KB` is what the largest flat binary in the package needs to run (from its bFLT header:
text, data, bss, stack and relocations; 0 when it has none). `DEPENDS` is comma-separated, or `-`. `INDEX.sig` is the Ed25519
signature of the whole `INDEX` file as 128 hex digits.

**State** in `/var/lib/dspkg/` (on `ROOTFS.IMG`):

| Path | |
|---|---|
| `lists/SOURCE.index`, `.index.sig` | the last verified index of each source |
| `installed/NAME.control` | name, version, source, SHA-256, depends, description of an installed package |
| `installed/NAME.files` | every file and link it installed (absolute paths): `remove` deletes exactly these |
| `installed/NAME.dirs` | its directories: `remove` deletes those left empty (deepest first), except `/usr/local`, `/usr/local/bin` and the other standard ones |
| `cache/` | downloads, deleted after installing |
| `tls-sessions` | dsget's TLS sessions, for resuming on the next run (mode 0600: it holds session secrets) |
| `lock` | a directory, while dspkg runs |

## Install, step by step

1. Resolve dependencies (depth first; already installed and up to date packages are skipped).
2. Room: the download plus the installed size plus 10% must fit in free disk; the package's `RAM-KB` must fit in MemFree + Cached.
   `-f` skips both.
3. Download, compare the SHA-256 with the index, check the paths (see above), unpack into `/var/lib/dspkg/stage`.
4. Refuse when a file would overwrite one that another package owns, or a system file that no package owns (`-f` overrides).
5. Copy into place, then delete what an older version had and the new one doesn't (upgrade), and write the manifest.

`remove` refuses when another installed package depends on the one being removed (unless both go in the same command, or `-f`).

## Publishing

Packages live in `packages/NAME/`. CI (`scripts/ci-build.sh dsi`) builds them into `out/packages/` and puts them in the build
artifact (`packages/`, unsigned). The workflow's `packages` job, for `main` or when started by hand, re-indexes and signs them with the
repository secret `DSPKG_SIGNING_KEY` and uploads them to the `packages` release (packages first, the index last).

One-time key setup (on the PC, in WSL):

```
python3 scripts/dspkg-tool.py keygen          # ~/.dspkg/dsix.pem (secret), and the public half in rootfs/etc/dspkg/keys/dsix.pub
cat ~/.dspkg/dsix.pem                         # paste this into GitHub: Settings > Secrets and variables > Actions >
                                              #   New repository secret, name DSPKG_SIGNING_KEY
```

Then commit `rootfs/etc/dspkg/keys/dsix.pub` (or send the hex line), so every build's `ROOTFS.IMG` trusts it. The workflow refuses to
publish if the secret does not match that file. Keep a copy of `~/.dspkg/dsix.pem` somewhere safe: losing it means a new key on
every DSi.

A local mirror instead of GitHub: `dspkg-tool.py keygen pc`, `dspkg-tool.py index DIR --key ~/.dspkg/pc.pem`,
`dspkg-tool.py serve DIR`, and a `pc http://PC-ADDRESS:8000 pc` line in `/etc/dspkg/sources`. (From WSL2 the DSi can only reach the
PC through a Windows port forward, so GitHub is the easier path.)

## Measuring

First console numbers (2026-12-02, DSi XL on a phone hotspot in Australia): a 206-byte INDEX over HTTPS from GitHub takes
3.2 s (two TLS handshakes, github.com then the download host); `dsverify` takes 0.68 s per signature check.
`doom` (1.97 MB download, 4.5 MB installed) downloads at 111-136 KB/s and runs. The first try froze the DSi while installing,
when the data was written three times without a sync; since the stage is renamed into place and synced, it installs fine.

`dspkg` prints the size, time and speed of every download, and how long the signature check took. `speedtest URL` (an `https://`
URL works once the ROM has TLS) times one download. Compare one small file over HTTPS with the same over HTTP to see the handshake
cost; GitHub costs two handshakes per file (the redirect).
