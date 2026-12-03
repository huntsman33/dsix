# dsix plan

Last updated 2026-12-03. Owner: Jack (deploys and tests). Claude writes the code.

**Goal:** a homebrew, MMU-less Linux for the Nintendo DSi with a Wi-Fi package manager (`dspkg`), on a modern kernel.
The first milestone is a Linux terminal booting in melonDS. The micro LLM from the original brief is a separate future
project and is not in this plan.

**Approach (decided 2026-11-30):** dsix is a **fork of [DSiLinux](https://github.com/TeamHarrisCali/DSiLinux)**, imported with
its full history. DSiLinux is DSLinux (uClinux 2.6.14) ported to DSi mode as 161 patches plus build scripts. It already
reports 16 MB RAM, SD, touch, sound, cameras and Wi-Fi working on a real DSi XL. We make it build reproducibly, boot and
debug it on Jack's hardware, add `dspkg`, then modernise the toolchain and the kernel. Background and evidence are in
[CONTEXT.md](CONTEXT.md), and the rules for parallel agent work are in [AGENTS.md](AGENTS.md).

**Ordering rule:** phases run in order, and each ends with a test on Jack's side. The core (Phases 0 to 2) is built
**sequentially** by one lead agent. The riskiest work, the toolchain and kernel upgrades, comes last, after `dspkg`. The
2.6.14 system stays as the working baseline until a modern kernel beats it.

**Reordered 2026-12-03 (Jack):** Phase 4 is the modern userland toolchain, Phase 5 is a Claude API command-line client on the
DSi (it builds on dsget's BearSSL code and the Phase 4 toolchain), and the modern kernel moves to Phase 6. On-device voice
recognition is a separate feasibility study.

---

## Phase 0: Fork and reproducible build

DSiLinux's scripts assume one person's PC (`~/Documents/Claude/...`, a local BlocksDS install, a Flatpak melonDS) and keep the
DSLinux tree as a git-ignored clone. dsix needs a build anyone can run.

**Status (2026-11-30): done.** First green run: commit `143dde6`. The DSi build takes about 15 minutes and the DS build about 25.

1. ✓ Import DSiLinux (history kept) into dsix and add PLAN/CONTEXT/AGENTS.
2. ✓ `scripts/fetch-deps.sh`: fetches `ipwndev/DSLinux` at `74f4eda53` into `work/dslinux` and applies `patches/` with `git am`.
   It also fetches the 2008 toolchain (full SHA-256 pinned), BusyBox 1.36.1 (SHA-256 pinned) and BlocksDS `ndstool`
   (built from commit `9435e06`). The toolchain and BusyBox fall back to the Wayback Machine when their sites time out.
3. ✓ `scripts/env.sh` replaces every hardcoded path. The defaults live under the git-ignored `work/`.
4. ✓ `scripts/ci-build.sh dsi|ds` and `.github/workflows/build.yml` build on every push to `main` and `claude/**`.
   Each run uploads two artifacts:
   - `dsix-dsi-<sha>`: `dslinux-dsimode-ci-<sha>-uc3.nds` (DSi-only header) and `-uc2.nds`, plus `linux/ROOTFS.IMG`
     (512 MiB ext2, with the apps, tools, terminfo and session hook installed), `linux/DSILOG.TXT`, `SHA256SUMS` and the build log.
     The ROM is 3.2 MB, with 885 KB left below the 4 MiB ceiling.
   - `dsix-ds-<sha>`: the stock upstream DS-mode ROM and a FAT32 `dldi.img` for melonDS. The ROM is 2,268,224 bytes,
     the same size as DSiLinux's Stage 1 build.
5. ✓ Patch `0162` leaves PIXIL out of the DSI product: its viewml browser failed to link in a fresh container.

Not done: a byte-for-byte comparison with a local build (no local Docker here), and a release-asset copy of the toolchain
(the Actions cache holds it for now). `scripts/release.sh` is unchanged for card installs on a Linux PC.

Risk: low to medium. The recipe is proven, but it has never run outside the original author's PC.

## Phase 1: First boot (emulator, then console)

**Status (2026-12-01): passed on the real console.** Jack's DSi XL (1.4.5A) has Unlaunch + TWiLight Menu++ and a NAND backup.
The CI build `01b5117` (`-uc3.nds`) boots from TWiLight to the desktop. Self-test: `MemTotal 13104 kB`, RAM PASS (16 MB real),
SD PASS, CLK PASS (ARM9 at 134 MHz), CONF PASS (root is `sd:/linux/ROOTFS.IMG`), ROOT ext2 read-write. The stock DS-mode build
was not tried. **melonDS 1.1 DSi mode shows a white screen** with the same ROM (direct boot). DSiLinux never got DSi mode
working in melonDS either, so the console is the test target. The melonDS cause is still open.

1. **melonDS DS mode, no dumps (sanity check).** Boot a stock DS-mode ROM (built from unpatched upstream in the same container) in melonDS with FreeBIOS, so the
   build is proven before anything DSi-specific. Expect a shell with 4 MB RAM.
   The DSi-mode ROM **cannot** run in DS mode: it needs 16 MB and faults without it.
2. **Console preparation (Jack, guide by Claude: `docs/CONSOLE-SETUP.md`).** Following dsi.cfw.guide: NAND backup first, then the
   exploit for the firmware version, then Unlaunch and TWiLight Menu++ on the 16 GB card. **Unlaunch is the only step in the
   project that writes the NAND and can brick the console**, so it's done by hand, and the backup is not optional.
3. **Dumps for melonDS DSi mode.** With dumpTool, Jack dumps his BIOS, firmware and NAND. They stay on his PC and never go in the
   repo. melonDS writes `nand.bin` on every start, so it gets its own copy.
4. **melonDS DSi mode:** the DSi-mode ROM with `ROOTFS.IMG` on an emulated SD image. Run the smoke tests in `docs/TESTING.md`.
5. **Real DSi:** copy `sd:/linux/ROOTFS.IMG`, `sd:/linux/DSILOG.TXT` and the ROM to the card and start it from TWiLight
   Menu++. Run the boot self-test (RAM, SD, CLK, CONF, ROOT all PASS) and the smoke tests.

**Done when (milestone 1):** a working terminal in melonDS. **Done when (phase):** the self-test passes on Jack's console.

## Phase 2: Debug and fill gaps on Jack's console

**Status (2026-12-01):** with the Atheros firmware installed (`docs/CONSOLE-SETUP.md` Part I), **WPA2 joined Jack's phone hotspot** on
channel 1 in about 28 s, with DHCP and DNS working. This is the first WPA2 join for this code. The scan still only sees channel 1. Baseline
speed: 1 MB in 50 s (about 20 KB/s) with `speedtest` (`rootfs/usr/bin/speedtest`). Patch `0163` moves the mailbox to CMD53 block
transfers (untested on the console). It falls back to byte transfers if a block read of the CCCR does not match.

DSiLinux was tested on a DSi XL. Jack's console may be a regular DSi, which has a different Wi-Fi board and possibly different
touch calibration.

1. Triage what fails on Jack's hardware, from `DSILOG.TXT` and photos, fixing one build per test cycle.
2. Close the open items from DSiLinux's roadmap that matter for a package manager:
   - **Wi-Fi speed:** about 17 KB/s today (SDIO bus 1-bit, one byte per command). Move to a 4-bit bus and CMD53 block transfers.
   - **Wi-Fi connect time:** about 30 to 50 s today.
   - **WPA2:** built, but it has never joined a network. Test on a WPA2 phone hotspot.
   - **Rejoin after a dropped connection.**
3. Make the "risky features off by default" switches explicit in one config file.

**Done when:** Wi-Fi joins Jack's network (or a hotspot) at every boot, and a 1 MB `wget` takes seconds, not minutes.

## Phase 3: `dspkg`, the package manager (the focus)

1. **Spec** `docs/DSPKG.md`: a plain-text index (name, version, size, SHA-256, depends), a `.tar.gz` package layout, a per-package
   file manifest for clean removal, and `/var/lib/dspkg` for state. Commands: `update`, `list`, `search`, `install`, `remove`, `upgrade`.
2. **Host side:** a small Python 3 server plus `dspkg-build` (pack a folder into a package and regenerate the index). It runs on
   Jack's PC over plain HTTP on the local network.
3. **Client:** a BusyBox `hush` script (`wget`, `tar`, `sha256sum`). It installs into `ROOTFS.IMG` only (`/usr/local`, `/opt`)
   and refuses packages that don't fit in free RAM or disk. Binaries are flat (`-elf2flt="-r"`).
4. **First packages:** the userland that DSiLinux moved out of the ROM (games, DOOM, tools), repackaged, so the 4 MiB ROM can shrink.
5. Optional: HTTPS once BusyBox `wget` with TLS is shown to fit in memory, with plain HTTP kept for the local network.

**Done when:** on the console, `dspkg update && dspkg install hello && hello` works, and `dspkg remove hello` leaves no files behind.

## Phase 4 (risky): modern toolchain for userland

The 2008 gcc 4.0.4 can't build most modern software, which limits what packages can exist. Details: [docs/TOOLCHAIN.md](docs/TOOLCHAIN.md).

**Status (2026-12-04): done.** On the DSi, cxxtest passes 6 of 6 and abitest passes 28 of 28, with epoll skipped because the kernel has none. The first console run found four failures, now fixed in the toolchain or the test (docs/TOOLCHAIN.md, Results). GCC 15.2 (C, C++), binutils 2.42, elf2flt 2024.02 and uClibc-ng 1.0.57,
built by `scripts/modern/build-toolchain.sh` on the host (no Docker) and in CI (job `modern`, cached).

1. ✓ A modern cross toolchain (GCC + binutils + uClibc-ng + elf2flt) for ARMv5TE, no MMU, flat binaries, in CI.
2. ABI compatibility with the 2.6.14 kernel. The code is EABI, but the kernel only knows the old ABI, so uClibc-ng is patched to
   make old-ABI system calls, with the old 64-bit argument passing and structure layouts. The headers only offer the system
   calls in the DSi kernel's own table, and our crt1 aligns the stack for EABI. ✓ under qemu-arm in CI and on the console.
   The console found one thing qemu couldn't: 2.6.14 drops the sixth argument of `sendto`/`recvfrom`, so they now go
   through `socketcall`.
3. Packages built with it: `abitest` (with `cxxtest`), `busybox-modern` (BusyBox 1.37.0) and `dsget-modern`. Comparing
   `dsget-modern -b` with `dsget -b` shows what the new compiler gains for Phase 5's TLS code. ✓ Public-key operations are
   about 2× faster (P-256 123 → 57 ms, RSA-2048 verify 74 → 33 ms), and the symmetric ciphers 1.15 to 1.6× faster.

**Done when:** a package built with the modern toolchain runs on the console under the existing kernel.

## Phase 5: Claude API command-line client

**Status (2026-12-03): built, host-tested, waiting for the console test.** `claude` ([docs/CLAUDE-CLI.md](docs/CLAUDE-CLI.md)) is a
dspkg package (`dspkg install claude`). Claude can write, edit and run scripts in `/home/claude` as tool calls, and the user
opens them in vi with `/edit`. Commands run as an unprivileged sandbox user (the kernel refuses writes to the root-owned
system), file tools are confined to the workspace, and anything outside it asks first. The API key lives root-only in
`/var/lib/claude/api-key` (`scripts/install-claude-key.sh`). Voice input is left for later (a hook in the input code).

A small C program, built with the Phase 4 toolchain, that talks to the Claude API over HTTPS from the DSi. It reuses dsget's
HTTP/1.1 and TLS client (`tools/dsget/https.c`, BearSSL, certificate checks, keep-alive, session resumption).

1. Spec first (`docs/CLAUDE-CLI.md`): commands, where the API key lives on the card (not in the ROM or the repo), how a
   conversation is kept, and the limits (16 MB RAM, the stack size, the 4 MiB ROM is not involved since it ships as a package).
2. Streaming responses (server-sent events), so text appears as it arrives on the 256x192 screen.
3. Ship it through `dspkg`.

**Done when:** on the console, a question typed on the DSi gets Claude's answer streamed to the screen.

## Phase 6 (riskiest, last): modern kernel

**What we checked (CONTEXT.md §6):** mainline Linux (7.4-rc5) still contains ARM946E-S CPU support (`CPU_ARM946E`, no-MMU, MPU),
flat binaries and ARM FDPIC. But on 32-bit ARM, a no-MMU build today means Cortex-M only (`ARM_SINGLE_ARMV7M`). There is no
Nintendo DS platform, and nothing in mainline can currently select an ARM946E platform. So this is a real port, not a rebase.

1. **Spike (time-boxed, about a week of work):** an out-of-tree `mach-nds` on the current LTS kernel, with Kconfig changes that
   allow a no-MMU ARMv5 platform, booting to a "hello" initramfs on the top-screen console in melonDS DSi mode. Measure kernel size
   against the 4 MiB ROM ceiling and RAM use against 16 MB.
2. If the spike passes, port the drivers one at a time to modern interfaces: ARM9/ARM7 FIFO, framebuffer (DRM or fbdev),
   input/touch, the SD block device (keeping the two-file confinement), sound (ALSA), and Wi-Fi last. The ARM7 program stays
   mostly as it is, because it is not Linux code.
3. Run the 2.6.14 and modern builds side by side until the modern one passes every Phase 1 to 3 test.

**Done when:** the modern-kernel build passes the Phase 1 self-test and `dspkg install` on the console. If the spike fails,
the kernel stays at 2.6.14 with the modern userland from Phase 4, and Jack decides whether to continue.
A modern kernel would also take EABI system calls natively, so the Phase 4 uClibc-ng patches would no longer be needed.

---

## Testing and hand-off loop

1. Claude pushes to the working branch, and CI builds it.
2. Claude posts what changed, what to test, and the expected result for each check.
3. Jack downloads the CI artifact, tests it (melonDS first, then the console), and reports pass/fail with photos or `DSILOG.TXT`.
4. One build per test cycle. Risky features are off by default.

## Out of scope (for now)

- The micro LLM from the original brief.
- A second SD card (the DSi has one slot, and we use the 16 GB card only).
- Writing anything to the NAND from Linux: never.

## Open questions

1. Is Jack's console a DSi or a DSi XL? It decides which Wi-Fi board we expect.
2. What is the DSi's system firmware version (System Settings, page 1)? It decides the exploit in Phase 1.
3. DSiLinux has no LICENSE file. Its patches are stated as GPL-2.0, but the scripts and docs have no stated licence. Jack could
   ask the author to add one (a GitHub issue on TeamHarrisCali/DSiLinux).
