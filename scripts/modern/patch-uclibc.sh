#!/bin/sh
# Adapts a uClibc-ng source tree to the DSi's kernel (docs/TOOLCHAIN.md, "The kernel ABI"). The C library is compiled as EABI code,
# like the programs, but the DSi's Linux 2.6.14 only takes old-ABI (OABI) system calls and lays out a few structures the old way:
#   1. every system call becomes "swi #0x900000+n": INTERNAL_SYSCALL_RAW/NCS are replaced (syscalls-oabi.h), syscall() too
#      (syscall.S), and the assembly files' EABI branches are switched off (__ARM_EABI__ -> __DSIX_EABI_KERNEL__, never defined)
#      in the files that make system calls, so their old-ABI branches are used. 64-bit arguments are then passed without the
#      EABI register-pair padding (__UCLIBC_SYSCALL_ALIGN_64BIT__ off), as the old kernel expects.
#   2. struct kernel_stat64 (stat64), struct flock64 (fcntl locks) and struct epoll_event get the old layout, where a 64-bit
#      field only needs 4-byte alignment; struct sembuf is padded to the old 8 bytes; uname() gets a big enough buffer (uname.c).
# The build checks the result: no EABI "svc 0" may be left in libc.a (build-toolchain.sh), and the tests run under qemu-arm,
# which handles an old-ABI call the way an old kernel does (tests/modern/abitest.c).
# Usage: patch-uclibc.sh UCLIBC-SOURCE-DIR
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
cd "$1"
A=libc/sysdeps/linux/arm
C=libc/sysdeps/linux/common
[ -f $A/bits/syscalls.h ] && [ -f $A/sysdep.h ] || { echo "patch-uclibc: no $A/bits/syscalls.h or sysdep.h: not a uClibc-ng tree?"; exit 1; }
[ -f .dsix-patched ] && { echo "patch-uclibc: already patched"; exit 0; }
warn() { echo "patch-uclibc: WARNING: $*"; }

echo "== 1. system calls"
# the files whose __ARM_EABI__ is about the kernel interface, not the C ABI
FILES="$A/sysdep.h $A/bits/kernel_stat.h $A/bits/uClibc_arch_features.h $A/bits/stat.h"
FILES="$FILES $(grep -lE '\b(swi|svc|DO_CALL|r7)\b|__NR_' $A/*.S $A/*.c 2>/dev/null | grep -v syscall-eabi.S || true)"
FILES="$FILES $(grep -l __ARM_EABI__ $C/*.c 2>/dev/null || true)"
for f in $FILES; do
	[ -f "$f" ] || continue
	if grep -q __ARM_EABI__ "$f"; then
		echo "-- $f:"; grep -n "__ARM_EABI__\|swi\|svc" "$f" | sed "s/^/   /"
		sed -i 's/__ARM_EABI__/__DSIX_EABI_KERNEL__/g' "$f"
		# but not the check that the compiler matches CONFIG_ARM_EABI (uClibc_arch_features.h)
		sed -i '/__CONFIG_ARM_EABI__/s/__DSIX_EABI_KERNEL__/__ARM_EABI__/g' "$f"
	fi
done
cat "$HERE/syscalls-oabi.h" >> $A/bits/syscalls.h
# the assembly files' DO_CALL: the old-ABI form. bits/syscalls.h defines a second DO_CALL for assembly, with one argument, so
# each .S that uses DO_CALL includes this header after its own includes.
cat > $A/dsix-oabi-call.h <<'EOS'
/* added by scripts/modern/patch-uclibc.sh: old-ABI system calls (swi #0x900000+n) for the DSi's 2.6.14 kernel */
#undef DO_CALL
/* DO_CALL(name) as in bits/syscalls.h, or DO_CALL(name, nargs) as in sysdep.h (which moves the 5th+ arguments into r4-r6) */
#define DO_CALL(syscall_name, args...) __DSIX_DO_CALL_##args(syscall_name)
#define __DSIX_DO_CALL_(name) swi SYS_ify (name);
#define __DSIX_DO_CALL_0(name) DOARGS_0 swi SYS_ify (name); UNDOARGS_0
#define __DSIX_DO_CALL_1(name) DOARGS_1 swi SYS_ify (name); UNDOARGS_1
#define __DSIX_DO_CALL_2(name) DOARGS_2 swi SYS_ify (name); UNDOARGS_2
#define __DSIX_DO_CALL_3(name) DOARGS_3 swi SYS_ify (name); UNDOARGS_3
#define __DSIX_DO_CALL_4(name) DOARGS_4 swi SYS_ify (name); UNDOARGS_4
#define __DSIX_DO_CALL_5(name) DOARGS_5 swi SYS_ify (name); UNDOARGS_5
#define __DSIX_DO_CALL_6(name) DOARGS_6 swi SYS_ify (name); UNDOARGS_6
#define __DSIX_DO_CALL_7(name) DOARGS_7 swi SYS_ify (name); UNDOARGS_7
EOS
echo "-- DO_CALL is defined in:"; grep -rln "define[[:space:]]*DO_CALL" libc ldso libpthread include 2>/dev/null | sed 's/^/   /'
for f in $(grep -l "DO_CALL" $A/*.S); do
	n=$(grep -n "^#[[:space:]]*include" "$f" | tail -1 | cut -d: -f1)
	[ -n "$n" ] || { warn "$f: no #include to follow"; continue; }
	sed -i "${n}a #include \"dsix-oabi-call.h\"" "$f"
	echo "-- $f: old-ABI DO_CALL"
done
# clone.S: the child ends with an EABI exit call written out (r7 = __NR_exit, swi 0). Only threads use clone, and there are none.
if grep -qE "^[[:space:]]*(swi|svc)[[:space:]]+#?0(x0)?[[:space:]]*(@.*)?$" $A/clone.S 2>/dev/null; then
	grep -nE -B3 "^[[:space:]]*(swi|svc)[[:space:]]+#?0(x0)?[[:space:]]*(@.*)?$" $A/clone.S | sed 's/^/   /'
	sed -i -E "s/^([[:space:]]*)(swi|svc)[[:space:]]+#?0(x0)?[[:space:]]*(@.*)?$/\1swi SYS_ify(exit)/" $A/clone.S
	echo "-- $A/clone.S: the child's exit call is old-ABI"
fi
if [ -f $A/syscall-eabi.S ]; then
	cp "$HERE/syscall.S" $A/syscall-eabi.S
	echo "-- $A/syscall-eabi.S replaced"
else
	warn "no $A/syscall-eabi.S; syscall() comes from:"; grep -rn "syscall" $A/Makefile.arch || true
fi

echo "== 2. structures"
# struct kernel_stat64: uClibc-ng packs it for the old ABI under "#ifndef __ARM_EABI__" (switched above); if it does not, pack it
if grep -q "packed" $A/bits/kernel_stat.h; then
	echo "-- kernel_stat64: packed (old layout)"; grep -n "packed\|DSIX" $A/bits/kernel_stat.h | sed 's/^/   /'
else
	perl -0pi -e 's/(struct kernel_stat64\s*\{[^}]*\})\s*;/$1 __attribute__((__packed__, __aligned__(4)));/ or die "no struct kernel_stat64\n"' $A/bits/kernel_stat.h
	echo "-- kernel_stat64: packed by patch-uclibc"
fi
# add an attribute after the closing brace of a structure, in whichever header defines it
attr() {	# struct-name attribute file...
	_s=$1; _a=$2; shift 2
	for _f; do
		[ -f "$_f" ] || continue
		if perl -0pi -e '$n = s/(struct '"$_s"'\s*\{[^}]*\})\s*(__EPOLL_PACKED)?\s*;/$1 '"$_a"';/g; END { exit($n ? 0 : 1) }' "$_f"; then
			echo "-- struct $_s: $_a ($_f)"; return 0
		fi
	done
	warn "struct $_s not found in $*"
}
attr flock "__attribute__((__packed__, __aligned__(4)))" $A/bits/fcntl.h $C/bits/fcntl.h include/bits/fcntl.h
attr flock64 "__attribute__((__packed__, __aligned__(4)))" $A/bits/fcntl.h $C/bits/fcntl.h include/bits/fcntl.h
attr epoll_event "__attribute__((__packed__, __aligned__(4)))" $C/sys/epoll.h include/sys/epoll.h $A/sys/epoll.h
attr sembuf "__attribute__((__aligned__(4)))" include/sys/sem.h $C/bits/sem.h $A/bits/sem.h include/bits/sem.h
if grep -q "_syscall1(int, uname" $C/uname.c 2>/dev/null; then
	cp "$HERE/uname.c" $C/uname.c; echo "-- uname.c replaced"
else
	warn "$C/uname.c is not the one-line syscall expected; uname() left as it is"; cat $C/uname.c 2>/dev/null | head -20
fi

# *at calls the 2.6.14 kernel lacks: some files call them without an #ifdef (renameat falls back to renameat2); those become
# functions that fail with ENOSYS. oabi-headers.py removed the numbers, so uClibc-ng's other files leave these calls out.
stub() {	# file function return-type args (prototype text)
	_f=$C/$1.c
	[ -f "$_f" ] || return 0
	_h=$(grep -o "libc_hidden_def *( *$2 *)" "$_f" || true)
	{ echo "/* $2: not in the DSi's 2.6.14 kernel (scripts/modern/patch-uclibc.sh) */"
	  echo "#include <sys/syscall.h>"; echo "#include <errno.h>"; echo "$3"
	  echo "$4 { __set_errno(ENOSYS); return -1; }"; echo "$_h"; } > "$_f"
	echo "-- $_f: $2 fails with ENOSYS"
}
stub renameat renameat "#include <stdio.h>" "int renameat(int oldfd, const char *old, int newfd, const char *new)"
stub sync_file_range sync_file_range "#include <fcntl.h>" "int sync_file_range(int fd, __off64_t offset, __off64_t nbytes, unsigned int flags)"

# adjtimex: uClibc-ng 1.0.57 builds it on clock_adjtime (2.6.39); 2.6.14 has the adjtimex call itself (124)
if [ -f $C/adjtimex.c ] && grep -q clock_adjtime $C/adjtimex.c; then
	_a=$(grep -E "^(libc_hidden_def|weak_alias|strong_alias)" $C/adjtimex.c || true)
	printf '/* adjtimex: the 2.6.14 call (scripts/modern/patch-uclibc.sh) */\n#include <sys/syscall.h>\n#include <sys/timex.h>\n_syscall1(int, adjtimex, struct timex *, buf)\n%s\n' "$_a" > $C/adjtimex.c
	echo "-- $C/adjtimex.c: the adjtimex call ($(echo $_a))"
fi

echo "== checks"
grep -n "ALIGN_64BIT\|DSIX_EABI" $A/bits/uClibc_arch_features.h | sed 's/^/   /' || true
grep -rn "__ARM_EABI__" $C/*.c $A/*.c $A/*.S 2>/dev/null | grep -v aeabi_ | sed 's/^/   left: /' | head -20 || true
touch .dsix-patched
