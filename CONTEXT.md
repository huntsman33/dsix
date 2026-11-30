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

**What this means:** forking DSLinux is clearly right, and a clean-room port isn't needed. **Decision (Jack, 2026-11-30):
reuse DSiLinux's patches with credit**, ported one at a time in the phase that needs them. Its first patches line up with our phases:

| DSiLinux patch | Our phase |
|---|---|
| `0001` CONFIG_NDS_DSI, 16 MB main RAM | 2 |
| `0002`, `0003`, `0009`, `0010` DSi internal SD via the ARM7 | 3 |
| `0006`-`0008` DSi-mode touchscreen via the codec | 2 |
| `0012`, `0024` card confined to two files, ext2 root image | 3 |
| `0004`, `0023` boot self-test | 3 |
| `0025`-`0028` power-off over I2C | 3 |
| `0005`, `0103`, `0113`, `0115`, `0119` Wi-Fi (DS chip, Atheros, WPA2) | 4 |
| `0029` onward: desktop, apps, games | out of scope |

Credit any reused patch in its commit message and in `CREDITS.md`. Kernel patches must stay GPL-2.0, because the
kernel is GPL-2.0-only. This repo's LICENSE file is GPL-3.0, which is fine for our own scripts and tools, so it
should say that `patches/` are GPL-2.0.

## 3. Build environment (reported by DSiLinux, matches the DSLinux wiki)

- Host: **Debian Wheezy 7.11 i386** in Docker (`i386/debian:wheezy`). apt needs `archive.debian.org` plus
  `wheezy/updates` security, `Acquire::Check-Valid-Until "false"`, and a `dist-upgrade` first.
- Toolchain: prebuilt `https://dslinux.org/toolchain/dslinux-toolchain-2008-01-24-i686.tbz` (about 25 MB, gcc 4.0.4).
  The 64-bit build of it segfaults, and it won't build from source with gcc 4.3+.
- **dslinux.org is blocked from Claude's cloud sandbox** (proxy 403, verified). GitHub Actions runners have open
  internet, so CI does the builds.
- Fixes needed on the git mirror: it drops empty directories (`user/TinySDGL/lib` must exist), and a checkout gives
  every file the same mtime, so autotools tries to regenerate (`aclocal-1.4 is needed`). The fix is to set increasing
  mtimes on sources, then generated files.
- Shallow clone of upstream: `--depth 1` works (verified).
- DSi-header repack needs BlocksDS `ndstool` (`-uc 3 -p 1`) and an ARM9 ELF with a dummy "DSi" `PT_LOAD` segment
  (flag `0x100000`) at `0x02400000`. The 2008 `ndstool` can't write DSi headers.

## 4. melonDS

- **DS mode needs no dumps:** FreeBIOS, generated firmware, direct boot. Unmodified DSLinux reached the init prompt
  this way (reported by DSiLinux Stage 1). This is Phase 1's target.
- DS mode gives 4 MB RAM, and DSLinux warns "Extra RAM NOT detected! You may experience crashes". Whether melonDS
  emulates the Slot-2 Memory Expansion Pak is **unverified**.
- The userland goes on a FAT **image** in DLDI image mode. **DLDI folder mode fails** with
  `FAT: bogus logical sector size 65535`. The whole-disk `/dev/dldi` mounts, but `/dev/dldi1` fails.
- **DSi mode needs Jack's own BIOS, firmware and NAND dumps**, so it is only possible after Phase 2 step 1.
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

## 6. Console preparation (Phase 2) and safety

- The authoritative guide is **dsi.cfw.guide**. Order: NAND backup, then exploit (Memory Pit through the Camera app,
  depending on firmware version), then Unlaunch, then TWiLight Menu++.
- **Unlaunch is the only NAND write in the project** and the only real brick risk. Jack does it by hand, following the guide.
- Linux never writes the NAND. The SD driver is confined to dsix's own files (PLAN.md Phase 3).
- Never commit BIOS, firmware or NAND dumps, or Nintendo's Wi-Fi firmware. `.gitignore` blocks the usual names.

## 7. Sources

- DSLinux mirror: https://github.com/ipwndev/DSLinux
- DSiLinux: https://github.com/TeamHarrisCali/DSiLinux (README, `docs/FEASIBILITY.md`, `docs/STAGE1.md`,
  `docs/STAGE2.md`, `docs/DSI-NOTES.md`, `docs/ROADMAP.md`, `scripts/Dockerfile`, `scripts/make-dsimode.sh`, `scripts/dsi-elf.sh`)
- keiichicom fork: https://github.com/keiichicom/dslinux
- DSLinux in 2024 (DS-mode Wi-Fi limits, toolchain needs i386): https://amihart.medium.com/dslinux-in-2024-7055fcd7dd5b
- DSLinux wiki, compiling: https://www.dslinux.org/wiki/CompilingDSLinux.html
- profi200 SD driver: https://github.com/profi200/dsi_sdmmc
- BlocksDS: https://blocksds.skylyrac.net/
- GBATEK hardware reference: https://problemkaputt.de/gbatek.txt
- Original brief: `dsi-homebrew-uclinux-llm-prompt.pdf` in the project files
