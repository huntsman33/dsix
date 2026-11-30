# dsix plan

Last updated 2026-11-30. Owner: Jack (deploys and tests). Claude writes the code.

**Goal:** a homebrew, MMU-less Linux for the Nintendo DSi. The first milestone is a Linux terminal that boots in
melonDS with basic BusyBox commands. Later phases add the real console, persistent storage, Wi-Fi and the `dspkg`
package manager. The micro LLM from the original brief is a separate future project and is not in this plan.

**Approach (decided 2026-11-30):** fork [DSLinux](https://github.com/ipwndev/DSLinux) (uClinux 2.6.14 for the DS)
and build on it, **porting [DSiLinux](https://github.com/TeamHarrisCali/DSiLinux)'s GPL-2.0 DSi patches step by step,
with credit**, instead of rewriting them. Each reused patch is applied, built and tested on its own, in the phase that
needs it. If the old tree proves more trouble than it's worth, fall back to a clean-room port (see "Fallback" below). Background
and evidence for every choice here is in [CONTEXT.md](CONTEXT.md). Rules for parallel agent work are in [AGENTS.md](AGENTS.md).

**Ordering rule:** phases run in order, and each one ends with a test on Jack's side before the next starts.
The core (Phases 0 to 3) is built **sequentially** by one lead agent. The riskiest, non-essential work (Wi-Fi,
`dspkg`) comes last. Low-risk side tasks are only handed to parallel subagents after Phase 1 passes (see AGENTS.md).

---

## Phase 0: Repo and reproducible build

**Why first:** the 2008 toolchain only runs on 32-bit Linux, and Jack's machine is Windows + VS Code. Every
later phase depends on a build anyone can run with one command.

Work:
1. Add upstream DSLinux as a pinned git submodule at `third_party/dslinux` (commit `74f4eda53`, the last commit
   of the `ipwndev/DSLinux` mirror). Our changes live as an ordered patch series in `patches/`, applied with `git am`.
   That keeps the 1 GB upstream tree out of our history and makes every change reviewable.
2. `docker/Dockerfile`: Debian Wheezy i386 build host (packages from archive.debian.org) plus the prebuilt
   `dslinux-toolchain-2008-01-24-i686.tbz`.
3. `scripts/`: `fetch-toolchain.sh` (download + SHA-256 check), `prepare-tree.sh` (apply patches, restore the empty
   directories the git mirror drops, fix autotools timestamps), `build.sh` (configure the product, `make`, collect outputs).
4. GitHub Actions workflow `.github/workflows/build.yml`: builds on every push, caches the toolchain and Docker image,
   and uploads the `.nds` and userland files as an artifact Jack can download. **GitHub Actions is the build machine.**
   The cloud sandbox Claude works in cannot reach dslinux.org, and Jack doesn't need a Linux PC.
5. `.gitignore` that blocks console dumps (BIOS, NAND, firmware) so they can never be committed.

**Done when:** a push to the branch produces a green build with `dslinux.nds` attached, and a fresh clone
reproduces it with `scripts/build.sh` inside Docker (Linux or WSL2).

Risk: low. The same recipe was proven in Nov 2026 by the DSiLinux project (CONTEXT.md §3).
The toolchain host (dslinux.org) is a single point of failure, so CI caches it and we keep a copy as a release asset.

## Phase 1: Linux terminal in melonDS (first milestone)

**Target:** melonDS in **DS mode**. It needs no console dumps (FreeBIOS, generated firmware, direct boot), so it
works today on a stock console owner's PC.

Work:
1. Build the stock DSLinux "Nintendo/DLDI" product from Phase 0 with a dsix boot banner and version string
   (first patch in the series).
2. `scripts/make-sd-image.sh`: build a FAT32 image holding the `linux/` userland, for melonDS's DLDI "image"
   mode. Folder mode is known not to work with this build.
3. `emulator/melonDS-ds.toml` plus `docs/TESTING.md`: exact melonDS settings and steps for Windows.
4. Smoke-test checklist for Jack: boot log, `#` prompt, on-screen keyboard typing, `ls /`, `cat /proc/meminfo`,
   `ps`, `vi`, `dmesg`, and the d-pad/A/B keys.
5. Check whether melonDS can emulate the Slot-2 Memory Expansion Pak. Without it DS mode has only 4 MB and prints
   "Extra RAM NOT detected". The shell still boots, but larger programs may crash. If melonDS supports the pak,
   enable it in the config.

**Done when:** Jack boots `dsix.nds` in melonDS and runs the smoke-test checklist at a working shell prompt.

Risk: low. Unmodified DSLinux has been shown to reach the shell in melonDS DS mode (CONTEXT.md §3).

## Phase 2: DSi mode, 16 MB, and the real console

Sequential steps, each tested before the next:

1. **Console preparation (Jack, using a written guide from Claude).** Follow the community guide at
   dsi.cfw.guide: NAND backup first (kept safe on the PC), then the Memory Pit exploit, Unlaunch and TWiLight Menu++
   on the 16 GB card. `docs/CONSOLE-SETUP.md` will tie each step to that guide, never replace it.
   Unlaunch writes to the console's NAND: **it is the only step in the whole project that can brick the DSi**,
   so the backup is not optional and Claude never automates it.
2. **Emulator DSi mode.** With the console prepared, Jack can dump his own DSi BIOS, firmware and NAND for melonDS
   DSi mode. These dumps stay on Jack's PC and never enter the repo.
3. **DSi header.** Repack the ROM with BlocksDS `ndstool` so the header says DSi (unit code 3, app flags bit 0),
   with the dummy ARM9i segment the loader needs. Without it the loader starts DS mode: 4 MB of mirrored RAM and a
   locked SD controller.
4. **16 MB RAM.** Kernel option `CONFIG_NDS_DSI`: MPU main-RAM region 16 MB, DTCM moved to `0x02FF0000`,
   `DRAM_SIZE 0x00FF0000`. Verify with `grep MemTotal /proc/meminfo` (expect about 12 to 14 MB) and a memory
   stress test, because mirrored 4 MB RAM once faked a "16 MB works" result.
5. **DSi-mode touch.** The touchscreen is read through the codec in DSi mode, so the ARM7 touch path changes.
6. **Real hardware.** Jack starts `dsix.nds` from TWiLight Menu++ and runs the Phase 1 checklist plus the RAM check.

**Done when:** the DSi-mode ROM reaches a shell on the real console, with about 12+ MB of usable RAM and working touch input.

Risk: medium. The ROM layout has a **4 MiB ceiling** for kernel + built-in filesystem in DSi mode
(ARM9i section at `0x02400000`), so the built-in programs must stay minimal from here on.

## Phase 3: SD card and persistent storage

1. **ARM7 SD driver** for the DSi's internal slot (TMIO controller at `0x04004800`), based on profi200's MIT
   `dsi_sdmmc`, behind DSLinux's existing block-device interface. Read-only first.
2. **Card safety rule (non-negotiable):** the card is never mounted as writable FAT. At boot the ARM7 parses the
   FAT32 itself, records the sector ranges of `sd:/dsix/ROOTFS.IMG` and `sd:/dsix/DSIX.LOG`, and refuses every
   access outside them, including raw access by root. A driver bug can then only damage our own image file, never
   TWiLight, Unlaunch's files or Jack's other data.
3. **Root filesystem:** a fixed-size ext2 image (`ROOTFS.IMG`, 256 to 512 MiB) built on the PC by
   `scripts/make-rootimg.sh`, holding `/etc`, `/usr`, `/home`. Programs on it are flat binaries linked with `-r`
   (load to RAM). ext2 gets no clean unmount on a freeze, so ship `scripts/rootfs-check.sh` (e2fsck) for the PC.
4. **Boot self-test** printed on screen: RAM, SD, clock, config, root mount, each PASS/FAIL.
5. **Logging without a cable:** `DSIX.LOG` collects dmesg and boot logs so Jack can send a log after any failure.
6. **Clean power-off** through the DSi power chip over I2C.

**Done when:** files written on the console survive a reboot, the self-test passes on hardware, and
`rootfs-check.sh` reports a clean image after a normal power-off.

Risk: medium to high. This is the first code that touches the card, so the first builds are read-only, and Jack
tests on a backed-up card.

## Phase 4 (riskiest, non-essential): Wi-Fi and `dspkg`

4a. **Wi-Fi via the DS-compatible chip:** open or WEP networks, 802.11b, 1 to 2 Mbit/s. DSLinux's original driver
    works on DSi hardware after known fixes (the LED write, channel tuning, rate list, TX start). Test against a
    phone hotspot or a dedicated open access point with MAC filtering.
4b. **`dspkg`:** a BusyBox-shell package manager. It fetches a plain-HTTP index and `.tar.gz` packages of
    ARMv5 flat binaries from a small Python server on Jack's PC, verifies SHA-256, and unpacks into the ext2 root.
    Spec first (`docs/DSPKG.md`): index format, package layout, install/remove/list, a file manifest per package
    for clean removal. Network access stays on the local network only, and TLS is deliberately left out.
4c. **Stretch: the DSi's own Atheros chip (WPA2, 802.11g).** Firmware upload, WMI, WPA2-PSK. Needs Nintendo's
    Wi-Fi firmware from Jack's own NAND dump, which is never redistributed. Only start this if 4a and 4b are solid.

**Done when:** on the console, `dspkg update && dspkg install hello` fetches and runs a package from the PC.

---

## Testing and hand-off loop

1. Claude pushes to the working branch, and CI builds it.
2. Claude posts what changed, what to test, and the expected result for each check.
3. Jack downloads the CI artifact, tests it (melonDS first, then hardware from Phase 2), and reports back:
   pass/fail, photos, or `DSIX.LOG`.
4. One build per test cycle. Risky features are off by default and turned on behind a config switch.

## Fallback: clean-room port

Trigger: Phase 0 or 1 stalls for more than about a week on toolchain or tree rot that can't be fixed.
Then: a minimal new kernel port (current Linux supports no-MMU ARMv5 in principle, but has no Nintendo DS platform)
or a small custom kernel built with BlocksDS. DSLinux and DSiLinux are used as hardware references only.
Jack decides before any switch.

## Out of scope (for now)

- The micro LLM (<1 MB, fixed-point) from the original brief: a future project. It needs Phase 3 storage first.
- A second 128 GB card: the DSi has one SD slot, and we use only the 16 GB FAT32 card.
- Writing anything to the DSi NAND from Linux: never.
- A graphical desktop, sound, cameras: possible later (DSiLinux has them), but not part of the core.

## Open questions

1. Does melonDS emulate the Memory Expansion Pak in DS mode? To be checked in Phase 1.
2. What is the DSi's system firmware version? It decides which exploit the console guide uses in Phase 2.
