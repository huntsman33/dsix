# The modern userland toolchain (Phase 4)

Programs for the DSi have been built with the 2008 DSLinux toolchain: gcc 4.0.4 and an old uClibc. That compiler can't build
most current C or any modern C++. The modern toolchain builds programs for the **same 2.6.14 kernel**, so the ROM doesn't change:
you install the programs with `dspkg`, and they run alongside the old ones.

| Part | Version | Notes |
|---|---|---|
| GCC | 15.2.0 | C and C++ (libstdc++), ARM946E-S, EABI, soft float |
| binutils | 2.42 | |
| elf2flt | 2024.02 | makes flat (bFLT) binaries, the format the no-MMU kernel loads |
| uClibc-ng | 1.0.57 | static only, no threads, patched for the old kernel (below) |
| kernel headers | Linux 4.4.302 | edited to list only the system calls 2.6.14 has |

Target triplet: `arm-dsix-uclinux-uclibcgnueabi`. The scripts are in `scripts/modern/`.

## Using it

Build it once on a Linux PC or WSL2 (no Docker needed). It takes about 40 minutes:

```sh
sudo apt-get install build-essential bison flex gawk texinfo xz-utils curl git python3 libgmp-dev libmpfr-dev libmpc-dev zlib1g-dev libzstd-dev qemu-user
scripts/modern/build-toolchain.sh          # into work/modern/toolchain
scripts/modern/test-qemu.sh                # abitest and cxxtest under qemu-arm
```

Then compile with `dsix-gcc` and `dsix-g++` from `work/modern/toolchain/bin`. They add the CPU options and make a flat binary.
`DSIX_STACK` sets the program's stack size (the default is 16384 bytes; a flat binary's stack can't grow):

```sh
export PATH=$PWD/work/modern/toolchain/bin:$PATH
dsix-gcc -O2 -o hello hello.c
DSIX_STACK=65536 dsix-g++ -O2 -o big big.cpp
arm-dsix-uclinux-uclibcgnueabi-flthdr hello      # flat header: sizes, stack, flags
```

**Packages:** a folder in `packages/` with a `build-modern` script (instead of `build`) is built with this toolchain by
`scripts/build-packages.sh --modern`. The script is sourced in a copy of the folder, with `$CC` and `$CXX`
(`dsix-gcc` and `dsix-g++`), `$CFLAGS`, `$TARGET` and `$DSIX_ROOT`. It puts its files under `root/usr/local/` or `root/opt/`.
Examples: `packages/abitest`, `packages/dsget-modern`, `packages/busybox-modern`. CI's `modern` job builds the toolchain
(cached while `scripts/modern/` doesn't change), runs the qemu tests, and builds these packages. The `packages` job publishes
them in the same signed index as the others.

## The kernel ABI: what had to be bridged

Every modern ARM Linux compiler produces **EABI** code. GCC dropped the old ARM ABI (OABI) in GCC 4.8. The DSi's kernel is 2.6.14,
which predates EABI (2.6.16). It was built with the old compiler and understands only OABI system calls. The calling
convention inside a program doesn't matter to the kernel, because each program is static and self-contained. What matters
is the boundary between the program and the kernel, and uClibc-ng owns that boundary. So the C library is compiled as EABI like
the program, and adapted where it talks to the kernel (`scripts/modern/patch-uclibc.sh`):

| Difference | OABI kernel (2.6.14) | EABI code | What the toolchain does |
|---|---|---|---|
| System call | `swi #0x900000+n` | `swi 0`, number in r7 | All of uClibc-ng's calls use the old form (`syscalls-oabi.h`, the assembly files' old-ABI branches). `syscall()` goes through the kernel's indirect call, `sys_syscall` (`syscall.S`). The build fails if `libc.a` has any EABI call left. |
| Syscall numbers | 2.6.14's table | everything up to 4.4 | `oabi-headers.py` reads the DSi kernel's own `calls.S` and removes from the headers every call it lacks (`openat`, `pselect6`, `utimensat` and so on), so uClibc-ng falls back to the older calls. |
| 64-bit arguments (`pread64`, `ftruncate64`…) | next two registers | an aligned register pair, so a padding register | No padding (`__UCLIBC_SYSCALL_ALIGN_64BIT__` off). |
| `long long` in structures | 4-byte aligned | 8-byte aligned | `stat64` (the kernel's copy), `flock64` and `epoll_event` get the old layout (packed, 4-byte aligned). |
| Structure sizes | rounded up to 4 bytes | exact | `uname()` gives the kernel a 392-byte buffer for its 390-byte structure. `struct sembuf` is padded to 8 bytes. |
| `statfs64` | checks for its 84-byte size | 88 bytes | Not used. `statfs64()` is built from the 32-bit `statfs`. |
| Stack at start | 4-byte aligned | 8-byte aligned required | Our own `crt1.o` (`dsix_start.S`) aligns it before `main`. Without that, `printf("%f")` and `long long` arguments come out wrong about half the time. |
| Floating point | FPA instructions, emulated by the kernel | soft float in libgcc | Each binary carries its own soft float, so no kernel emulation is involved. |

Programs are non-PIC flat binaries loaded into RAM (`elf2flt -r`): the kernel applies their relocations at load, as it does for
the old ones. The 2.6.14 loader takes flat format version 4, which elf2flt still writes.

**Checks.** `abitest` (in the `abitest` package) tests each row above against the running kernel. It covers system calls with
0 to 6 arguments, stat64 fields, 64-bit offsets, `fcntl` locks, `epoll`, `uname`, `statfs`, vfork+exec, signals and
`sigreturn`, timers, the stack alignment, soft float, 64-bit division, malloc, and UDP over loopback. `abitest -n github.com`
also checks DNS and a TCP connect over Wi-Fi. `cxxtest` covers C++: static constructors, exceptions, the containers and iostreams.
In CI both run under qemu-arm, which handles an old-ABI call the way an old kernel does. Two checks can't be trusted there and
are allowed to fail: qemu lays out `epoll_event` the EABI way, and exec of a flat binary needs binfmt_misc. Only the DSi shows
which system calls 2.6.14 is missing.

**Known limits.**
- No threads (no TLS in 2.6.14 for this CPU, and no NPTL without an MMU). C++ is built single-threaded.
- No `fork()`, only `vfork()`, as with every no-MMU Linux.
- System calls newer than 2.6.14 don't exist: `openat()` and friends, `pipe2`, `accept4`, `getrandom`, inotify beyond 2.6.14's.
  Programs that need them fail to link rather than fail at run time.
- `posix_fadvise` isn't available (2.6.14's call takes its arguments in a different order).
- SysV semaphores with more than one operation per `semop` call are untested.

## Results

**CI, 2026-12-03 (qemu-arm 8.2, `-cpu arm946`):** `libc.a` has 224 system call instructions, all old-ABI. abitest passed 28
of 29 checks; the one failure is epoll, which qemu can't check. cxxtest passed 6 of 6. Package sizes:

| Package | Download | Installed | RAM to run |
|---|---|---|---|
| abitest (abitest + cxxtest) | 338 KB | 825 KB | 789 KB (cxxtest, with iostreams) |
| busybox-modern | 251 KB | 430 KB | 454 KB |
| dsget-modern | 91 KB | 157 KB | 204 KB |

Getting there took these fixes to uClibc-ng. Its assembly files take their `DO_CALL` from `bits/syscalls.h`, not only
from `sysdep.h`. `clone.S` writes out its child's exit call. A few functions call newer system calls with no fallback:
`renameat` and `sync_file_range` now fail with ENOSYS, and `adjtimex` uses the 2.6.14 call. The library must not be built
as PIC (`DOPIC`) when the programs aren't. qemu only passes six registers through the indirect `sys_syscall`, so calls
with a constant number use the direct form.

**Console:** not yet run.
