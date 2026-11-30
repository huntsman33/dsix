# AGENTS.md

Instructions for AI coding agents (the lead agent and any subagents) working in this repo.
Read [PLAN.md](PLAN.md) for the phases and [CONTEXT.md](CONTEXT.md) for the hardware facts before changing anything.

## How work is split

- **The core is built sequentially by one lead agent.** Phases 0 to 3 of PLAN.md (build system, boot, DSi mode,
  SD/storage) touch the kernel, the ARM7 program and the card. They run in order, one change at a time, each tested
  by Jack before the next.
- **Subagents run only after Phase 1 has passed** (Jack has a working shell in melonDS). Before that, nothing runs in parallel.
- Subagents only take tasks from the **parallel task list** below, or tasks the lead agent adds to it under the same rules.
- The lead agent owns `third_party/`, `patches/`, `docker/`, `.github/workflows/` and every kernel or ARM7 change.
  Subagents never edit those paths.

## Rules for every agent

1. **Never write the DSi NAND**, and never add code that could. Linux selects SD port 0 only.
2. **Never commit console dumps** (BIOS, firmware, NAND), Nintendo code or Nintendo's Wi-Fi firmware. Don't remove
   `.gitignore` entries that block them. Facts learned from dumps (register values, addresses) may be written down.
3. **Card safety:** code that runs on the console may only read or write `sd:/dsix/ROOTFS.IMG` and `sd:/dsix/DSIX.LOG`.
   Anything that touches other sectors is a lead-agent change and gets reviewed first.
4. **ARM7 code: every hardware wait has a timeout**, and there are no BIOS SWI calls in interrupt context. A stuck ARM7 freezes the console.
5. **Licences:** files in `patches/` and kernel code are GPL-2.0-only. Scripts and tools may be GPL-3.0 (the repo LICENSE).
   Code reused from DSiLinux, BlocksDS (zlib/MIT) or dsi_sdmmc (MIT) is credited in the commit message and in `CREDITS.md`.
6. **Branches:** never push to `main`. Each subagent works in its own git worktree and branch, named
   `agent/<task-id>-<short-name>`, and opens a PR into the lead's integration branch.
7. **One task, disjoint files.** A subagent edits only the files its task lists. If it needs anything else, it stops
   and reports back instead of widening the change.
8. **Builds** happen in CI or in the Docker build image (`docker/Dockerfile`). The cloud sandbox can't reach dslinux.org.
9. **Report honestly:** say what was built, what ran, and what is untested. "Builds" is not "works on the console".
   Only Jack's test results count as hardware verification.
10. Target constraints to remember: no MMU (no `fork()`, use `vfork()`), no FPU (integer math), gcc 4.0.4 (C89/gnu89,
    no newer builtins), uClibc, elf2flt flat binaries, `#!` not supported (run scripts as `/bin/sh script`), and a
    4 MiB ROM ceiling for the kernel plus built-in files in DSi mode.

## Parallel task list (low risk, unlocked after Phase 1)

Each task is host-side or userland-only. None touches the kernel, the ARM7 or the card driver, and each can be
checked without the console.

| ID | Task | Files it may touch | Done when |
|---|---|---|---|
| T1 | `docs/TESTING.md`: melonDS setup on Windows, smoke-test checklist, how to send logs | `docs/TESTING.md` | Jack can follow it unaided |
| T2 | `docs/CONSOLE-SETUP.md`: Phase 2 console preparation, linking each step to dsi.cfw.guide (NAND backup first) | `docs/CONSOLE-SETUP.md` | Reviewed by the lead agent, matches the guide |
| T3 | `scripts/make-sd-image.sh`: FAT32 image for melonDS DLDI image mode | `scripts/make-sd-image.sh` | Image mounts on Linux and in melonDS |
| T4 | `scripts/make-rootimg.sh` and `scripts/rootfs-check.sh`: build and e2fsck the ext2 root image on the PC | those two scripts | Builds an image, and `e2fsck` reports it clean |
| T5 | CI quality checks: shellcheck on `scripts/`, markdown link check | `.github/workflows/lint.yml` (new file only) | Green on the current tree |
| T6 | `docs/DSPKG.md`: `dspkg` spec (index format, package layout, manifest, SHA-256, install/remove/list) | `docs/DSPKG.md` | Reviewed by the lead agent |
| T7 | `dspkg` host server: small Python 3 HTTP server plus a packaging tool that builds the index from a folder of `.tar.gz` | `tools/dspkg-server/` | Unit tests pass, and `curl` fetches the index |
| T8 | `dspkg` client as a BusyBox shell script (msh/hush compatible, uses `wget`, `tar`, `sha256sum` if present) | `userland/dspkg/` | Passes against T7 on a PC with BusyBox; console test waits for Phase 4 |
| T9 | Trimmed BusyBox config proposal for the 4 MiB ROM ceiling (size report only, no switch-over) | `docs/BUSYBOX-SIZE.md` | Lists applets, sizes and the proposed cut |
| T10 | Small userland ports as flat binaries (for example `hello` and `tree`) to become the first `dspkg` packages | `userland/<app>/` | Builds in the Docker image, runs in melonDS |

The lead agent may add tasks to this table. A task is low-risk only if it is host-side or userland-only, has
disjoint files, can be checked without the console, and can be reverted by dropping one PR.

## Handing work back

A subagent finishes with a PR and a short report: what it changed, how it checked the result (commands and output),
what is untested, and anything it found that the lead agent should know (add it to CONTEXT.md in the same PR if it's a lasting fact).
