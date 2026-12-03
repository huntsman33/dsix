#!/usr/bin/env python3
"""Make the kernel headers' asm/unistd.h describe the DSi's kernel (docs/TOOLCHAIN.md, "The kernel ABI").

The DSi runs Linux 2.6.14, which takes only old-ABI (OABI) system calls: "swi #0x900000+n". The modern toolchain compiles
EABI code, and the uClibc-ng it builds makes OABI calls. This script edits the installed headers so that uClibc-ng only
sees the system calls that kernel really has:
  1. it reads the kernel's own syscall table (DSLinux linux-2.6.x/arch/arm/kernel/calls.S) and removes every __NR_ name
     whose number is missing there or is sys_ni_syscall, so uClibc-ng falls back to the older calls (openat -> open, ...);
  2. it removes a few that exist in 2.6.14 under the same number with a different meaning or structure size (see STRIP);
  3. it makes __NR_SYSCALL_BASE 0x900000 whatever the ABI, so every __NR_x is the OABI number;
  4. if the 2.6.14 table has no direct socket or SysV IPC calls, it brings back socketcall / ipc, which the EABI headers hide.
  5. it removes the six-argument calls that 2.6.14 enters without a wrapper (see SIXTH), and brings back socketcall for them.
Usage: oabi-headers.py CALLS.S UNISTD.H
"""
import re
import sys

# Present in 2.6.14 under the same number, but unusable from EABI code as uClibc-ng would call them:
#   arm_fadvise64_64 (270): 2.6.14 has sys_fadvise64_64 there, with the arguments in another order.
#   statfs64, fstatfs64: the kernel checks the size argument against its 84-byte OABI struct; EABI's is 88. Without them
#   uClibc-ng builds statfs64() from the 32-bit statfs call.
STRIP = {"arm_fadvise64_64", "statfs64", "fstatfs64"}
# 2.6.14's vector_swi pushes only the fifth argument (r4); the sixth (r5) reaches the kernel only through a "_wrapper" entry
# (futex, ipc, mmap2...). sendto and recvfrom have none, so the kernel reads garbage for their address length (EINVAL).
# 2.6.16 pushes r4 and r5 for every call. Without __NR_sendto/__NR_recvfrom, uClibc-ng uses socketcall (102), which copies all
# six arguments from memory. Measured on the DSi 2026-12-03: direct sendto to 127.0.0.1 failed with EINVAL.
SIXTH = {"sendto": 290, "recvfrom": 292}


def read_table(path):
    src = open(path).read()
    src = re.sub(r"/\*(?!\s*\d+\s*\*/).*?\*/", " ", src, flags=re.S)   # drop comments except "/* 123 */" markers
    table, pos = [], 0
    tok = re.compile(r"/\*\s*(\d+)\s*\*/|\.long\s+(\w+)|\b(?:CALL|OBSOLETE)\((\w+)\)|\b(?:ABI|NATIVE)\((\w+)\s*,\s*\w+\)|\.rept\b")
    for m in tok.finditer(src):
        if m.group(0).startswith(".rept"):
            break
        if m.group(1) is not None:
            n = int(m.group(1))
            if n != len(table):
                sys.exit("calls.S: marker /* %d */ found at entry %d: the table could not be read" % (n, len(table)))
            continue
        table.append(m.group(2) or m.group(3) or m.group(4))
    if len(table) < 250 or table[3] != "sys_read" or table[4] != "sys_write":
        sys.exit("calls.S: %d entries, [3]=%s [4]=%s: not the table expected" % (len(table), table[3:4], table[4:5]))
    return table


def main(calls, unistd):
    table = read_table(calls)
    have = {i for i, f in enumerate(table) if f != "sys_ni_syscall"}
    print("2.6.14 syscall table: %d entries, %d implemented, last %d (%s)" % (len(table), len(have), len(table) - 1, table[-1]))
    text = open(unistd).read()
    if "__dsix_oabi" in text:
        sys.exit("%s: already edited" % unistd)
    removed = []

    def edit(m):
        name, num = m.group(1), int(m.group(2))
        if num in have and name not in STRIP and not (name in SIXTH and not table[num].endswith("_wrapper")):
            return m.group(0)
        removed.append("%s(%d)" % (name, num))
        return "/* __NR_%s (%d): not usable on the DSi's 2.6.14 kernel */" % (name, num)
    text = re.sub(r"^#define\s+__NR_(\w+)\s+\(__NR_SYSCALL_BASE\s*\+\s*(\d+)\)", edit, text, flags=re.M)
    kept = len(re.findall(r"^#define\s+__NR_\w+\s+\(__NR_SYSCALL_BASE", text, flags=re.M))
    if kept < 200:
        sys.exit("%s: only %d syscalls left: wrong file?" % (unistd, kept))
    tail = ["", "/* __dsix_oabi: added by scripts/modern/oabi-headers.py (docs/TOOLCHAIN.md) */",
            "#ifndef __dsix_oabi", "#define __dsix_oabi 1",
            "/* the DSi's kernel takes only old-ABI calls, swi #0x900000+n, whatever ABI the program is compiled for */",
            "#undef __NR_SYSCALL_BASE", "#define __NR_SYSCALL_BASE 0x900000"]
    socket = 281 in have and table[281] == "sys_socket"
    ipc = 298 in have and "sem" in table[298]
    print("direct socket calls (281 socket): %s; direct SysV IPC calls (298): %s" % ("yes" if socket else "NO", "yes" if ipc else "NO"))
    sixth = [n for n, i in SIXTH.items() if i in have and not table[i].endswith("_wrapper")]
    if sixth and 102 not in have:
        sys.exit("2.6.14 table: %s lose their sixth argument and there is no socketcall" % ", ".join(sixth))
    if not socket or sixth:
        tail += ["/* socketcall (102): for every socket call if 2.6.14 has no direct ones, else for %s (SIXTH) */"
                 % ", ".join(sixth or ["all"]), "#undef __NR_socketcall",
                 "#define __NR_socketcall (__NR_SYSCALL_BASE+102)"]
    if not ipc:
        tail += ["/* 2.6.14 has no direct SysV IPC calls: use ipc (117) */", "#undef __NR_ipc", "#define __NR_ipc (__NR_SYSCALL_BASE+117)"]
    tail += ["#endif", ""]
    open(unistd, "w").write(text + "\n".join(tail))
    print("removed %d syscall numbers: %s" % (len(removed), " ".join(removed)))
    print("kept %d" % kept)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
