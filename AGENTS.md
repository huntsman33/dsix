# AGENTS.md

Instructions for AI coding agents (the lead agent and any subagents) working in this repo.
Read [PLAN.md](PLAN.md) for the phases and [CONTEXT.md](CONTEXT.md) for the hardware facts before changing anything.

## How work is split

- **The core is built sequentially by one lead agent.** Phases 0 to 2 of PLAN.md (reproducible build, first boot, debugging on
  Jack's console) touch the build, the kernel patches, the ARM7 program and the card. They run in order, one change at a time,
  each tested by Jack before the next. Phases 4 and 5 (toolchain, kernel) are lead-agent work too.
- **Subagents run only after Phase 1 has passed** (a working shell in melonDS and the self-test passing on Jack's console).
  Before that, nothing runs in parallel.
- Subagents only take tasks from the **parallel task list** below, or tasks the lead agent adds to it under the same rules.
- The lead agent owns `patches/`, `scripts/Dockerfile`, `scripts/build-*.sh`, `scripts/release.sh`, `scripts/make-dsimode.sh`,
  `scripts/dsi-elf.sh`, `.github/workflows/build.yml` and every kernel or ARM7 change (anything under `work/dslinux/linux-2.6.x`
  or the ARM7 sources). Subagents never edit those paths.
- dsix is a fork of DSiLinux. Its docs (`docs/DSI-NOTES.md` above all) are required reading before touching hardware code.

## Rules for every agent

1. **Never write the DSi NAND**, and never add code that could. Linux selects SD port 0 only.
2. **Never commit console dumps** (BIOS, firmware, NAND), Nintendo code or Nintendo's Wi-Fi firmware. Don't remove
   `.gitignore` entries that block them. Facts learned from dumps (register values, addresses) may be written down.
3. **Card safety:** code that runs on the console may only read or write `sd:/linux/ROOTFS.IMG` and `sd:/linux/DSILOG.TXT` (enforced by the ARM7).
   Anything that touches other sectors is a lead-agent change and gets reviewed first.
4. **ARM7 code: every hardware wait has a timeout**, and there are no BIOS SWI calls in interrupt context. A stuck ARM7 freezes the console.
5. **Licences:** files in `patches/` and kernel code are GPL-2.0-only. Scripts and tools may be GPL-3.0 (the repo LICENSE).
   Code reused from DSiLinux, BlocksDS (zlib/MIT) or dsi_sdmmc (MIT) is credited in the commit message and in `CREDITS.md`.
6. **Branches:** never push to `main`. Each subagent works in its own git worktree and branch, named
   `agent/<task-id>-<short-name>`, and opens a PR into the lead's integration branch.
7. **One task, disjoint files.** A subagent edits only the files its task lists. If it needs anything else, it stops
   and reports back instead of widening the change.
8. **Builds** happen in CI or in the Docker build image (`scripts/Dockerfile`). The cloud sandbox can't reach dslinux.org.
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
| T1 | `docs/TESTING.md`: melonDS setup on Windows (DS and DSi mode), smoke-test checklist, how to send `DSILOG.TXT` | `docs/TESTING.md` | Jack can follow it unaided |
| T2 | `docs/CONSOLE-SETUP.md`: console preparation linked step by step to dsi.cfw.guide (NAND backup first) | `docs/CONSOLE-SETUP.md` | Reviewed by the lead agent, matches the guide |
| T3 | Windows helpers: PowerShell versions of the card-copy and log-read steps (`scripts/card.sh`, `scripts/cardlog.sh`) | `scripts/win/` | Copies to a test folder and reads a sample log |
| T4 | CI quality checks: shellcheck on `scripts/`, markdown link check | `.github/workflows/lint.yml` (new file only) | Green on the current tree |
| T5 | `docs/DSPKG.md`: `dspkg` spec (index format, package layout, manifest, SHA-256, commands) | `docs/DSPKG.md` | Reviewed by the lead agent |
| T6 | `dspkg` host server and `dspkg-build` (Python 3, standard library only), with unit tests | `tools/dspkg-server/` | Tests pass, and `curl` fetches the index |
| T7 | `dspkg` client as a BusyBox `hush` script (`wget`, `tar`, `sha256sum`) | `userland/dspkg/` | Passes against T6 on a PC with BusyBox 1.36; the console test waits for Phase 3 |
| T8 | Repackage the apps DSiLinux installs into `ROOTFS.IMG` (`scripts/install-apps.sh`) as `dspkg` packages | `packages/` | Each package builds in CI and installs in the PC test |
| T9 | ROM size report: what is in the 4 MiB ROM, and what could move to packages (report only, no switch-over) | `docs/ROM-SIZE.md` | Lists contents, sizes and a proposed cut |
| T10 | Licence and credits tidy-up: `CREDITS.md` listing DSLinux, DSiLinux, BlocksDS, dsi_sdmmc, Peanut-GB and doomgeneric with their licences | `CREDITS.md` | Reviewed by the lead agent |

The lead agent may add tasks to this table. A task is low-risk only if it is host-side or userland-only, has
disjoint files, can be checked without the console, and can be reverted by dropping one PR.

## Handing work back

A subagent finishes with a PR and a short report: what it changed, how it checked the result (commands and output),
what is untested, and anything it found that the lead agent should know (add it to CONTEXT.md in the same PR if it's a lasting fact).
