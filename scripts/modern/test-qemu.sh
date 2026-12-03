#!/bin/sh
# Runs the toolchain's test programs (packages/abitest: abitest, cxxtest) under qemu-arm (docs/TOOLCHAIN.md). qemu's user mode
# loads flat binaries and treats an old-ABI system call (swi #0x900000+n) the way an old kernel does, including the old structure
# layouts and 64-bit argument passing, so it checks most of the uClibc-ng adaptation without a DSi. It does not know which calls
# 2.6.14 lacks, and it lays out struct epoll_event the EABI way even for old-ABI calls, so "epoll" is allowed to fail here.
# The DSi is the real test: dspkg install abitest.
# Needs qemu-user (qemu-arm). To let abitest's vfork+exec start the flat binary again, flat binaries are registered with
# binfmt_misc when sudo allows it; otherwise that check is allowed to fail too.
# Usage: scripts/modern/test-qemu.sh
set -e
DSIX_ROOT=$(cd "$(dirname "$0")/../.." && pwd)
TC=${MODERN_TC:-$DSIX_ROOT/work/modern/toolchain}
OUT=$DSIX_ROOT/work/modern/test
QEMU=$(command -v qemu-arm || command -v qemu-arm-static) || { echo "no qemu-arm (apt install qemu-user)"; exit 1; }
export PATH="$TC/bin:$PATH"
mkdir -p "$OUT"
dsix-gcc -O2 -D_FILE_OFFSET_BITS=64 "$DSIX_ROOT/packages/abitest/abitest.c" -o "$OUT/abitest" -lm
[ -x "$TC/bin/dsix-g++" ] && DSIX_STACK=32768 dsix-g++ -O2 "$DSIX_ROOT/packages/abitest/cxxtest.cpp" -o "$OUT/cxxtest"
arm-dsix-uclinux-uclibcgnueabi-flthdr "$OUT/abitest"
printf '#include <stdio.h>\nint main(int c, char **v) { printf("hello from %%s, %%d args, %%.2f\\n", v[0], c, 2.5); return 0; }\n' > "$OUT/hello.c"
dsix-gcc -O2 "$OUT/hello.c" -o "$OUT/hello"
CPU=arm946
"$QEMU" -cpu $CPU "$OUT/hello" > /dev/null 2>&1 || CPU=arm926
if ! "$QEMU" -cpu $CPU "$OUT/hello" a b; then	# the smallest program fails: show where
	echo "== hello failed under qemu: system calls, then the last code it ran"
	"$QEMU" -cpu $CPU -strace "$OUT/hello" 2>&1 | tail -20
	"$QEMU" -cpu $CPU -d in_asm,cpu,nochain -D "$OUT/qemu.log" "$OUT/hello" > /dev/null 2>&1 || true
	grep -m 3 "^IN:" -A 3 "$OUT/qemu.log"; echo ...; tail -60 "$OUT/qemu.log"
	echo "== hello.gdb"
	arm-dsix-uclinux-uclibcgnueabi-readelf -S "$OUT/hello.gdb" | head -30
	arm-dsix-uclinux-uclibcgnueabi-objdump -d "$OUT/hello.gdb" | head -60
	exit 1
fi
export QEMU_CPU=$CPU
ALLOW="epoll"
if [ -w /proc/sys/fs/binfmt_misc/register ] || sudo -n true 2> /dev/null; then
	[ -e /proc/sys/fs/binfmt_misc/dsix-bflt ] ||
		echo ":dsix-bflt:M::bFLT::$QEMU:" | sudo -n tee /proc/sys/fs/binfmt_misc/register > /dev/null || ALLOW="$ALLOW vfork+exec"
else
	ALLOW="$ALLOW vfork+exec"
fi
echo "qemu: $("$QEMU" --version | head -1), cpu $CPU; allowed to fail under qemu: $ALLOW"
BAD=0
for t in abitest cxxtest; do
	[ -f "$OUT/$t" ] || { echo "($t not built: no C++)"; continue; }
	echo "== $t"
	( cd "$OUT" && TMPDIR=$OUT "$QEMU" "./$t" -v 2>&1 || true ) | tee "$OUT/$t.log"
	for f in $(awk '$2 == "FAIL" { print $1 }' "$OUT/$t.log"); do
		case " $ALLOW " in *" $f "*) echo "($f: allowed under qemu)" ;; *) BAD=$((BAD + 1)) ;; esac
	done
	grep -q "^$t: [0-9]* passed" "$OUT/$t.log" || { echo "$t did not finish"; BAD=$((BAD + 1)); }
done
[ $BAD = 0 ] && echo "qemu tests: OK" || { echo "qemu tests: $BAD failures"; exit 1; }
