# dsix context: key findings

Research notes behind [PLAN.md](PLAN.md), gathered 2026-11-30. Each finding says where it comes from.
"Verified" means checked directly in this session (cloned and read the source, HTTP checks).
"Reported" means another project documents it and we haven't reproduced it yet.

## 1. Project setup (from Jack, 2026-11-30)

- Test devices: **melonDS** on Jack's PC, and a **Nintendo DSi** that is currently stock (no exploits, no Unlaunch).
- Storage: **one 16 GB SD card, FAT32, currently empty** (shows as `E:` on Windows). Only this card is used.
  The DSi has a single SD slot, so the brief's second 128 GB card is dropped.
- Development: VS Code on Windows. Claude writes the code, and Jack deploys and tests.
- Priorities: kernel port and the package manager. The micro LLM is a future project.
- Milestone 1: a Linux terminal booting in melonDS with basic commands and no package installer.

## 2. Prior art: most of this has been done before

| Project | What it is | State |
|---|---|---|
| [ipwndev/DSLinux](https://github.com/ipwndev/DSLinux) | Git mirror of the original DSLinux SVN. uClinux, kernel `2.6.14-hsc0`, uClibc, BusyBox, `vendors/Nintendo/{DLDI,NDS,...}` products. GPL-2.0. | **Verified**: cloned. Last commit `74f4eda53` (2014-08-31, "added read me"). Working tree about 1 GB, `.git` about 230 MB. |
| [TeamHarrisCali/DSiLinux](https://github.com/TeamHarrisCali/DSiLinux) | DSLinux ported to the DSi **in DSi mode**: 16 MB RAM, internal SD, DSi touch, sound, cameras, 3D, both Wi-Fi chips, a desktop. Stored as **161 patches** on top of `ipwndev/DSLinux` plus build scripts. Patches are stated as GPL-2.0. | **Verified**: cloned. Last commit 2026-11-19. Its README reports these features working on a real DSi XL. It was also written with Claude. |
| [keiichicom/dslinux](https://github.com/keiichicom/dslinux) | 2025 proof of concept `dsilinux.nds`. The author gave up on the SD driver. | **Reported** by DSiLinux's analysis as a DS-header ROM, so it never really got 16 MB. Not useful as a base. |
| [profi200/dsi_sdmmc](https://github.com/profi200/dsi_sdmmc) | MIT DSi SD/MMC driver for devkitPro. | Basis of DSiLinux's ARM7 SD code. |
| BlocksDS (libnds, dswifi, ndstool) | Modern DS/DSi homebrew SDK. | Source of DSi touch, mic, camera and Atheros Wi-Fi knowledge, and the `ndstool` that writes DSi headers. |

**What this means:** a clean-room port isn't needed. **Decision (Jack, 2026-11-30): dsix is a fork of DSiLinux**, imported
with its full history (213 commits, last 2026-11-19), so the patches and their authorship are kept. DSiLinux's own docs
(`docs/DSI-NOTES.md`, `docs/STAGE3.md`, `docs/ROADMAP.md`) are the detailed reference. The main patch groups are:

| DSiLinux patch | Area |
|---|---|
| `0001` CONFIG_NDS_DSI, 16 MB main RAM | 16 MB DSi-mode RAM |
| `0002`, `0003`, `0009`, `0010` DSi internal SD via the ARM7 | internal SD |
| `0006`-`0008` DSi-mode touchscreen via the codec | touch |
| `0012`, `0024` card confined to two files, ext2 root image | storage safety |
| `0004`, `0023` boot self-test | diagnostics |
| `0025`-`0028` power-off over I2C | power |
| `0005`, `0103`, `0113`, `0115`, `0119` Wi-Fi (DS chip, Atheros, WPA2) | Wi-Fi |
| `0029` onward: desktop, apps, games | desktop and apps (kept) |

**Licensing:** kernel patches must stay GPL-2.0, because the kernel is GPL-2.0-only. DSiLinux's README states its patches
are GPL-2.0, but the repo has **no LICENSE file**, so its scripts and docs have no stated licence. dsix's own LICENSE is
GPL-3.0 and applies to new dsix scripts and tools only. Asking the DSiLinux author to add a licence would settle it.

**DSiLinux's own roadmap already lists `dspkg`** ("after BusyBox: `wget` with HTTPS makes it possible") and a "new kernel and
modern compiler" ("months of work").

**Known gaps from its roadmap (2026-11-19):** Atheros Wi-Fi at about 17 KB/s (SDIO bus 1-bit, CMD52 one byte per command),
about 30 to 50 s to join, WPA2 built but never joined a network, no rejoin after a drop, deep sleep switches the console off
(pinned), and microphone noise. It was tested only on a **DSi XL** (Wi-Fi board DWM-W024).
The 4 MiB ROM ceiling is already tight, so most programs live in `ROOTFS.IMG`.

## 3. Build environment (reported by DSiLinux, matches the DSLinux wiki)

- Host: **Debian Wheezy 7.11 i386** in Docker (`i386/debian:wheezy`). apt needs `archive.debian.org` plus
  `wheezy/updates` security, `Acquire::Check-Valid-Until "false"`, and a `dist-upgrade` first.
- Toolchain: prebuilt `https://dslinux.org/toolchain/dslinux-toolchain-2008-01-24-i686.tbz` (about 25 MB, gcc 4.0.4).
  The 64-bit build of it segfaults, and it won't build from source with gcc 4.3+.
- **dslinux.org is blocked from Claude's cloud sandbox** (proxy 403, verified), and it **timed out from GitHub's runners** on
  the first CI run but answered on the next one. `fetch-deps.sh` falls back to the Wayback Machine. The toolchain's full
  SHA-256 is `40e938b51fed9705308c9d71f8854d51de89c1972295cd89ae8e5e128f933aed`. busybox.net also failed once from CI,
  and the Wayback copy passed the checksum.
- Claude's sandbox can't download Actions artifacts (blob storage is blocked), so CI logs are read through the jobs API.
- In a fresh Wheezy container, PIXIL's viewml (DSI product) fails to link with `undefined reference to yylex`, because its Makefile
  regenerates the parser with the host's bison/flex at every build. Patch `0162` turns PIXIL off.
- Fixes needed on the git mirror: it drops empty directories (`user/TinySDGL/lib` must exist), and a checkout gives
  every file the same mtime, so autotools tries to regenerate (`aclocal-1.4 is needed`). The fix is to set increasing
  mtimes on sources, then generated files.
- Shallow clone of upstream: `--depth 1` works (verified).
- DSiLinux's scripts hardcode the author's paths: `~/Documents/Claude/DSLinuxDSi-third-party/`, `/opt/wonderful/thirdparty/blocksds/...`
  and a Flatpak melonDS (6 occurrences in `scripts/*.sh`). Phase 0 replaces them.
- DSi-header repack needs BlocksDS `ndstool` (`-uc 3 -p 1`) and an ARM9 ELF with a dummy "DSi" `PT_LOAD` segment
  (flag `0x100000`) at `0x02400000`. The 2008 `ndstool` can't write DSi headers.

## 4. melonDS

- **DS mode needs no dumps:** FreeBIOS, generated firmware, direct boot. Unmodified DSLinux reached the init prompt
  this way (reported by DSiLinux Stage 1). This is Phase 1 step 1 (a stock DS-mode build, as a sanity check).
- DS mode gives 4 MB RAM, and DSLinux warns "Extra RAM NOT detected! You may experience crashes". Whether melonDS
  emulates the Slot-2 Memory Expansion Pak is **unverified**.
- The userland goes on a FAT **image** in DLDI image mode. **DLDI folder mode fails** with
  `FAT: bogus logical sector size 65535`. The whole-disk `/dev/dldi` mounts, but `/dev/dldi1` fails.
- **DSi mode needs Jack's own BIOS, firmware and NAND dumps**, so it is only possible after Phase 1 step 2 (console preparation).
  melonDS opens `nand.bin` read-write on every DSi start, so keep a separate copy for testing.

## 5. DSi hardware facts that shape the design

- ARM946E-S @ 134 MHz in DSi mode (the loader already sets it), **MPU but no MMU**, no FPU, 8 KB I-cache, 4 KB D-cache.
  ARM7TDMI @ about 33 MHz with 64 KB IWRAM.
- **A plain DS header runs in DS mode**: 4 MB RAM mirrored (it can fake a "16 MB works" test), locked SD, DS touch.
  The header must be unit code 3 (DSi only) or 2.
- 16 MB RAM at `0x02000000`. Kernel config: MPU region 16 MB, DTCM moved from `0x027C0000` (inside RAM at 16 MB) to
  `0x02FF0000`, `DRAM_SIZE 0x00FF0000` (top 64 KB reserved). Usable `MemTotal` is about 12 to 14 MB.
- **ROM ceiling: kernel + built-in filesystem must end below `0x02400000` (4 MiB)** in DSi mode, so big programs go on the SD root image.
- No MMU means no `fork()` (BusyBox `msh`/`hush`, no bash), every allocation is a contiguous power-of-two block
  (fragmentation kills big programs), and binaries are elf2flt flat files. From the SD image they need `-elf2flt="-r"`.
  Always link through `ucfront-gcc`, or startup dies in `__uClibc_init`.
- No `#!` support in this kernel, and `execvp` doesn't fall back to the shell, so scripts are run as `/bin/sh script`.
- The ARM7 does SD, touch, sound, power and Wi-Fi, all interrupt driven. **Any unbounded wait on the ARM7 freezes the
  whole system.** Every hardware wait must have a timeout, and there must be no BIOS SWI calls from ARM7 interrupt context.
- SD: TMIO controller at `0x04004800`, port 0 only (the NAND is never selected). ARM9 and ARM7 share one request block,
  and the mutex must cover the whole request, from filling the buffer to copying the reply out. A shorter lock once
  corrupted the ext2 image.
- Display: `/dev/fb0` is the top screen, 256x192 RGB555 (red in the low bits, bit 15 = opaque). The bottom screen is
  touch input (on-screen keyboard).
- Input: d-pad = arrows, A = Enter, B = Space. The tty gets presses with auto-repeat but no releases.
- Power chip: I2C device `0x4A`. The DS-style SPI power chip doesn't answer on a DSi, and polling it hangs the ARM7.
- Wi-Fi: two chips. The DS-compatible one (open/WEP, 802.11b, 1 to 2 Mbit/s) is selected with `GPIO_WIFI` bit 8 and
  works with DSLinux's old driver after fixes. The Atheros AR6013 (WPA2) sits on SDIO at `0x04004A00` and needs
  Nintendo's firmware from the owner's NAND dump (title `0003000f/484e4341`), which must never be redistributed.

## 6. Modern kernel: what mainline supports (checked 2026-11-30 against torvalds/linux master, 7.4-rc5)

- `arch/arm/mm/Kconfig` still has `CPU_ARM946E` (`depends on !MMU`, CPU_32v5, CP15 MPU) and `CPU_ARM940T`. **Verified.**
- `fs/Kconfig.binfmt` still has `BINFMT_FLAT` (uClinux flat binaries) and `BINFMT_ELF_FDPIC` (which allows ARM). **Verified.**
- `arch/arm/Kconfig`: `ARM_SINGLE_ARMV7M` is `def_bool !MMU`, so a no-MMU ARM kernel today means Cortex-M. Nothing selects
  `CPU_ARM946E`, and there is no Nintendo DS platform. **Verified.**
- So a modern DSi kernel needs a new out-of-tree platform, Kconfig changes to allow a no-MMU ARMv5 platform, and every
  `mach-nds` driver rewritten for modern APIs. No-MMU support for anything except Cortex-M is also at risk of further removal
  upstream (there was a 2025 Linux Plumbers BoF on 32-bit and no-MMU Linux). That is why the kernel upgrade is the last phase
  and starts with a time-boxed spike.
- Size check needed: a modern no-MMU kernel plus initramfs must fit the 4 MiB DSi-mode ROM ceiling (or load the rest from SD).

## 7. Console preparation (Phase 1) and safety

- The authoritative guide is **dsi.cfw.guide**. Order: NAND backup, then exploit (Memory Pit through the Camera app,
  depending on firmware version), then Unlaunch, then TWiLight Menu++.
- **Unlaunch is the only NAND write in the project** and the only real brick risk. Jack does it by hand, following the guide.
- Linux never writes the NAND. The ARM7 SD driver refuses every sector outside `sd:/linux/ROOTFS.IMG` and `sd:/linux/DSILOG.TXT` (DSiLinux patch `0012`), and it never mounts the card as writable FAT.
- Never commit BIOS, firmware or NAND dumps, or Nintendo's Wi-Fi firmware. `.gitignore` blocks the usual names.

## 8. Sources

- DSLinux mirror: https://github.com/ipwndev/DSLinux
- DSiLinux (forked into this repo): https://github.com/TeamHarrisCali/DSiLinux (README, `docs/FEASIBILITY.md`, `docs/STAGE1.md`,
  `docs/STAGE2.md`, `docs/DSI-NOTES.md`, `docs/ROADMAP.md`, `scripts/Dockerfile`, `scripts/make-dsimode.sh`, `scripts/dsi-elf.sh`)
- keiichicom fork: https://github.com/keiichicom/dslinux
- DSLinux in 2024 (DS-mode Wi-Fi limits, toolchain needs i386): https://amihart.medium.com/dslinux-in-2024-7055fcd7dd5b
- DSLinux wiki, compiling: https://www.dslinux.org/wiki/CompilingDSLinux.html
- profi200 SD driver: https://github.com/profi200/dsi_sdmmc
- BlocksDS: https://blocksds.skylyrac.net/
- GBATEK hardware reference: https://problemkaputt.de/gbatek.txt
- Mainline Linux Kconfig files: https://github.com/torvalds/linux (`arch/arm/Kconfig`, `arch/arm/mm/Kconfig`, `fs/Kconfig.binfmt`)
- Original brief: `dsi-homebrew-uclinux-llm-prompt.pdf` in the project files
