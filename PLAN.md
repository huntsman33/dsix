# dsix plan

Last updated 2026-11-30. Owner: Jack (deploys and tests). Claude writes the code.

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

---

## Phase 0: Fork and reproducible build

DSiLinux's scripts assume one person's PC (`~/Documents/Claude/...`, a local BlocksDS install, a Flatpak melonDS) and keep the
DSLinux tree as a git-ignored clone. dsix needs a build anyone can run.

1. ✓ Import DSiLinux (history kept) into dsix and add PLAN/CONTEXT/AGENTS.
2. Pin upstream: `scripts/fetch-upstream.sh` shallow-clones `ipwndev/DSLinux` at `74f4eda53` into `work/dslinux`, then applies
   `patches/` in order with `git am`.
3. Make the third-party inputs fetchable and checksummed: the 2008 toolchain (`dslinux-toolchain-2008-01-24-i686.tbz`) and
   BlocksDS `ndstool` for the DSi header. Replace every hardcoded path with variables that default to `work/third_party/`.
4. GitHub Actions `.github/workflows/build.yml`: builds the Wheezy i386 Docker image, runs `scripts/build-dsi.sh` and the DSi
   repack, then uploads as an artifact the DSi-mode ROM, a stock DS-mode ROM, `ROOTFS.IMG` and the build log.
   GitHub Actions is the build machine (dslinux.org is blocked from Claude's sandbox, and Jack has no Linux PC).
   It caches the toolchain and keeps a copy as a release asset in case dslinux.org disappears.
5. A `scripts/release.sh` mode for CI (no card copy) alongside the existing local mode.

**Done when:** a push produces a green CI run whose artifact holds `dsix-dsi.nds`, the stock DS-mode ROM and `ROOTFS.IMG`, and the
ROM matches a local Docker build byte for byte (or the differences are explained).

Risk: low to medium. The recipe is proven, but it has never run outside the original author's PC.

## Phase 1: First boot (emulator, then console)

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

The 2008 gcc 4.0.4 can't build most modern software, which limits what packages can exist.

1. Build a modern cross toolchain (current GCC + binutils + uClibc-ng + elf2flt) for ARMv5TE, no-MMU, flat binaries, in Docker and CI.
2. Prove ABI compatibility with the 2.6.14 kernel: syscalls, the flat-binary loader version, and the stack and relocation formats.
3. Rebuild BusyBox and a few packages with it, and ship them through `dspkg`.

**Done when:** a package built with the modern toolchain runs on the console under the existing kernel.

## Phase 5 (riskiest, last): modern kernel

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
