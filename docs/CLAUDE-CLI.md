# claude: Claude on the DSi

**Status (2026-12-04): built and tested on a PC (31 host tests pass). On the console, `claude --check` found system files left world-writable by umask 0; version 1.1 adds the lockdown that closes them, and `--check` passes on the console. Version 1.2 handles the DSi terminal's backspace and arrow keys.** Phase 5 of [PLAN.md](../PLAN.md).

`claude` is a command-line client for the Claude API that runs on the DSi. You chat with Claude, and Claude can write shell
scripts in a workspace folder, edit them and run them, as tool calls. You can open any of those files in vi and run them
yourself. Everything Claude runs is sandboxed so it can't damage the system. It ships as a `dspkg` package, so it installs over
Wi-Fi with no new ROM.

```
claude              chat (a new conversation)
claude -c           go on with the last conversation
claude -p "TEXT"    one message, print the answer, leave
claude -y           Claude's sandboxed commands run without asking
claude -m MODEL     another model for this run
claude --check      test the sandbox: what could Claude's commands change?
claude --lockdown   close every file outside the workspace to Claude's commands again
```

In the chat:

```
/edit FILE     open a workspace file in vi (busybox-modern vi)
!COMMAND       run a command yourself, in the workspace, sandboxed (e.g. !./hello.sh)
/ls            the workspace's files
/retry         send the last message again (after a network error)
/clear         start a new conversation
/model NAME    opus, sonnet, haiku (the latest of each) or a full model id
/effort LEVEL   low, medium, high, xhigh, max (or default)
/auto on|off   run Claude's sandboxed commands without asking
/cost          tokens used this session and the approximate price
/quit          leave (the conversation is kept for claude -c)
```

A line that ends with `\` goes on to the next line. Ctrl-C stops Claude's answer or a running command.

The CLI edits the input line itself, because the DSi's terminal sends `^H` for backspace (the kernel's line mode expects
DEL) and ANSI codes for the arrow keys, which would otherwise end up in the text. Backspace (either code) deletes a character,
also back across a wrapped line; Ctrl-U clears the line, Ctrl-W deletes a word; up and down bring back the last 8 lines;
Ctrl-D on an empty line leaves. Left and right and other escape codes are ignored.

## Pieces

| Where | What |
|---|---|
| `tools/claude/claude.c` | the chat, the API call (streamed server-sent events), the agent loop, the commands |
| `tools/claude/tools.c` | the tools Claude can call |
| `tools/claude/sandbox.c` | path checks, running commands as the sandbox user, `--check` |
| `tools/claude/json.c` | a small JSON tree (parse, build, write) without floating point |
| `tools/dsget/https.c` | the HTTPS client shared with dsget (BearSSL, certificates checked, keep-alive, TLS session resumption) |
| `packages/claude/` | the dspkg package (`build-modern`: built with the Phase 4 toolchain); depends on `busybox-modern` for vi |
| `scripts/install-claude-key.sh` | writes the API key into the card's `ROOTFS.IMG` from the PC |
| `tools/claude/test/` | host tests: a stand-in for the API (`mock_api.py`) and `run-tests.sh` |

## Tools

Claude gets three tools:

| Tool | What it does | Asks you? |
|---|---|---|
| `bash` (Anthropic's bash tool) | one command in a fresh BusyBox hush shell, as the sandbox user, in the workspace | yes, unless `/auto on`, `-y` or `auto_approve=1`; `a` at the question approves the rest of the session |
| `str_replace_based_edit_tool` (Anthropic's text editor tool) | `view`, `create`, `str_replace`, `insert` | inside the workspace: no. Outside it: yes, every time |
| `system_command` | one command as root, outside the sandbox, with a reason shown to you | yes, every time, and `-y` does not change that |

The two Anthropic tools have their input format built into the model, so Claude knows them well; their schemas are not sent.
A new file that starts with `#!` (or ends in `.sh`) is made executable. Command output is kept to the first and last 6,000
characters, a file view to 12,000 characters, and the editor handles files up to 1 MB.

The editor for `/edit` is `busybox-modern vi` (BusyBox 1.37's vi; the ROM's BusyBox 1.36 is built without it), so the package
depends on `busybox-modern`, which now includes vi. `editor=vi` uses a `vi` on the PATH instead.

## The sandbox

Jack's requirement: Claude's tools must not be able to corrupt the ROM or the system. The layers, from the bottom:

1. **The ROM and the boot files can't be reached at all.** `/` is the read-only romfs inside the ROM. The card's FAT
   partition (the `.nds` files, TWiLight Menu++, Unlaunch's files) is never mounted: the ARM7 lets Linux reach only
   `sd:/linux/ROOTFS.IMG` and `sd:/linux/DSILOG.TXT`, and Linux never writes the NAND (AGENTS.md rules 1 and 3). This holds for
   anything running in Linux, root included.
2. **Claude's commands run as an unprivileged user.** The CLI runs as root, and for each command it starts a child that
   drops to uid/gid 2000 (`sandbox_uid`/`sandbox_gid`), with no supplementary groups, in a new session, with the workspace
   (`/home/claude`) as its folder, a clean environment (no API key) and only stdin (`/dev/null`), stdout and stderr open.
   Every file in `ROOTFS.IMG` belongs to root (`scripts/make-rootimg.sh` builds it so), so the kernel itself refuses any write
   to `/usr`, `/etc`, `/var/lib/dspkg`, other users' files in `/home` and so on, whatever the script does. The workspace is
   the only place on the card it can write, plus `/tmp` (RAM).
3. **Limits** on each command: a wall-clock timeout (`command_timeout`, 120 s), the largest file it may write
   (`max_file_kb`, 4 MB), at most 16 processes for the sandbox user (`max_processes`), no core files. When the command ends,
   anything it left running in its session is killed.
4. **The file tools check every path.** Paths are resolved (`..` and links included). Anything outside the workspace needs
   your yes, every time. A link that points out of the workspace counts as outside. Inside the workspace, the file operations
   also run with the sandbox user's file-system identity (`setfsuid`), so a link a script planted can't turn a write into a
   write as root.
5. **The CLI's own folder is never reachable by tools**, not even with your yes: `/var/lib/claude` (the API key, the saved
   conversation, the TLS sessions) is root-only (mode 0700), and the editor tool refuses it outright.
6. **Lockdown: system files are closed to the sandbox user.** DSLinux boots with umask 0, so files that the boot scripts
   write (`/etc/passwd`, `/etc/hosts`) and that `dspkg` installs (`/var/lib/dspkg/installed/*`, `/usr/local/bin`) come out
   world-writable, and the first `claude --check` on the console found 37 of them. So on its first start (or with
   `claude --lockdown`) the CLI walks the whole tree and removes group and other write permission from everything outside
   the workspace, and gives any file the sandbox user owns there back to root. It leaves `/proc`, `/sys`, `/dev`, `/tmp`,
   `/var/tmp`, `/var/run`, `/var/lock` and sticky folders alone. Every later start does a quick pass over the folders where
   new files appear (`/etc`, `/var`, `/home`, `/usr/local`, `/opt`, `/root` and their `/media/linux` copies). `lockdown=0`
   turns it off.
7. **Anything outside the sandbox needs your yes:** the `system_command` tool and editor paths outside the workspace show
   exactly what will happen and wait for `y`.

`claude --check` tests the sandbox on the console: it becomes the sandbox user, tries to create files in `/`, `/bin`,
`/usr/bin`, `/usr/local/bin`, `/etc`, `/home`, `/var/lib/dspkg`, `/media/linux`, `/boot`, `/lib`, tries to change
`/usr/bin/dspkg` and `/etc/passwd` and to read the API key, and then walks the whole file tree looking for anything else it
could write. It ends with `Sandbox check: PASS` or lists what failed (and suggests `claude --lockdown`).

What the sandbox does **not** stop:

- **Network access.** Sandboxed commands can use `wget` and the network. They can't read the API key, so they can't leak it.
- **Filling the disk.** `ROOTFS.IMG` is made with no blocks reserved for root (`mke2fs -m 0`), so a runaway script could fill
  the free space with files up to 4 MB each. That breaks nothing, and deleting the files in `/home/claude` undoes it.
- **Using up memory or CPU.** There is no MMU and no memory limit per process on 2.6.14, so a script can still make the DSi slow
  or run out of memory until the timeout ends it. Worst case is a reboot, with no damage to the card.
- **Files root creates while the CLI runs** (for example a new `/etc/resolv.conf` from DHCP) are world-writable until
  the next start's quick pass. The real fix is `umask 022` early in the ROM's boot script, which needs a new ROM.
- **A program that leaves its session** (calls `setsid` itself) can outlive the command. It still runs as the sandbox user.
- What you approve. A `system_command` runs as root.

## The API key

The key lives in `/var/lib/claude/api-key` inside `ROOTFS.IMG`: one line, owned by root, mode 0600, in a folder of mode 0700.
It is never in the repository, the ROM, the package or the environment of a command, and the sandbox user can't read it.
`ANTHROPIC_API_KEY` in the environment overrides the file (for tests on a PC).

Put it there from the PC with `scripts/install-claude-key.sh` (it asks for the key without showing it), or on the DSi:
`echo sk-ant-... > /var/lib/claude/api-key; chmod 600 /var/lib/claude/api-key` (long to type on the DSi's keyboard).

Make a separate key for the DSi in the Claude Console (Settings, API keys), in a workspace with a monthly spend limit: the key
sits on an SD card, and a lost card means a key to revoke.

## Settings

`/var/lib/claude/config`, `key=value` lines. All of them, with their defaults, are in
`/usr/local/share/claude/config.example`. The ones you are most likely to change:

| Setting | Default | |
|---|---|---|
| `model` | `claude-opus-5-5` | `claude-sonnet-5-5` or `claude-haiku-5-5` answer faster and cost less |
| `effort` | `medium` | `low` gives quicker, shorter answers |
| `auto_approve` | `0` | `1`: Claude's sandboxed commands run without asking |
| `command_timeout` | `120` | seconds per command |
| `workspace` | `/home/claude` | |
| `columns` | the terminal's | word-wrap width; `0` turns wrapping off |

## How it talks to the API

- `POST https://api.anthropic.com/v1/messages` with `stream: true`, API version `2026-10-21`. Text is printed as it arrives,
  word-wrapped to the screen, with typographic quotes and dashes turned into ASCII (`ascii=1`).
- Adaptive thinking (`thinking: {type: adaptive}`) with `output_config.effort`. Thinking is not shown (the screen is small):
  `thinking...` stands in while Claude thinks. Thinking blocks are kept, with their signatures, and sent back unchanged.
- Prompt caching for the whole conversation (top-level `cache_control`), so each turn re-reads the history at the cache price.
- Server-side refusal fallbacks (`fallbacks: "default"`, beta `server-side-fallback-2026-07-01`): if a request is declined by
  the model's safety classifiers, another model continues, and the CLI says so. `fallbacks=0` turns this off. If a request is
  declined anyway, your message is taken back and the CLI says why.
- Errors 429, 500-504 and 529 are retried three times (2, 5, 15 s). A dropped connection keeps your message: `/retry`.
- The conversation is saved after every step in `/var/lib/claude/conversation.json` (root only). The request grows with the
  conversation; past 400 KB the CLI suggests `/clear`, since everything is in 16 MB of RAM.
- TLS: certificates are checked against `/usr/share/dsget/roots.pem` (it has Google Trust Services, which Anthropic's API uses).
  Sessions and checked certificates are kept in `/var/lib/claude/tls-sessions`, so later runs skip most of the handshake.

`/cost` estimates the price from the token counts and these list prices (US$ per million tokens, input / output):
Opus 5.5 4 / 20, Sonnet 5.5 2 / 10, Haiku 5.5 0.10 / 0.50.

## Voice input, later

Not built. The plan from the feasibility study (PR #8, `docs/VOICE-FEASIBILITY.md` on its branch): the Claude API takes no
audio, so dictation means recording from `/dev/dsp` while a button is held, sending it to a cloud speech-to-text service over
the same HTTPS client, and putting the text into the input line to edit before sending. The hook is `voice_input()` in
`claude.c` and the `/voice` command, which for now only says it isn't built.

## Testing

On a PC (as root, because the sandbox switches users): `sudo tools/claude/test/run-tests.sh`. It builds the CLI for the PC and
runs it against `mock_api.py`, a stand-in for the API that streams scripted replies and saves every request. It checks the
tool loop, the editor, the sandbox (writes outside the workspace, reading the key, links out of the workspace, the timeout,
`--check`), what is sent (thinking blocks with signatures, tool results, headers), refusals, a cut-off tool input, an API error
with `/retry`, and a fallback. CI runs it in the `modern` job.

What only the console can show: the TLS handshake with api.anthropic.com on the DSi, the time to the first word, memory use
over a long conversation, vi on the DSi's terminal, and `--check` on the real `ROOTFS.IMG`.
