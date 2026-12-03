#!/bin/sh
# Builds the modern userland toolchain for the DSi (docs/TOOLCHAIN.md): GCC 15 (C and C++), binutils, elf2flt and uClibc-ng, for
# ARM946E-S flat binaries that run on the DSi's own Linux 2.6.14 kernel. Runs on the host (any x86-64 Linux, WSL2 included; no
# Docker), needs: gcc g++ make bison flex gawk texinfo xz-utils curl git python3 perl libgmp-dev libmpfr-dev libmpc-dev zlib1g-dev libzstd-dev.
#
# Output in $MODERN_TC (default work/modern/toolchain):
#   bin/dsix-gcc, bin/dsix-g++   compile and link a DSi program (bFLT); DSIX_STACK sets its stack size (default 16384)
#   bin/arm-dsix-uclinux-uclibcgnueabi-*   the plain tools
# Steps: binutils -> elf2flt (against that binutils) -> kernel headers, edited for the 2.6.14 kernel (oabi-headers.py) -> GCC
# (C only, no libc) -> uClibc-ng, patched for old-ABI system calls (patch-uclibc.sh), with our crt1 (dsix_start.S) -> GCC (C, C++).
# A finished toolchain is kept while scripts/modern/ is unchanged (stamp file); --force rebuilds it.
# Logs: work/modern/logs/. Usage: scripts/modern/build-toolchain.sh [--force]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
DSIX_ROOT=$(cd "$HERE/../.." && pwd)
. "$HERE/versions.sh"
WORK=${MODERN_WORK:-$DSIX_ROOT/work/modern}
PREFIX=${MODERN_TC:-$WORK/toolchain}
SYSROOT=$PREFIX/$TARGET/sysroot
SRC=$WORK/src
BUILD=$WORK/build
LOGS=$WORK/logs
JOBS=${JOBS:-$(nproc)}
export PATH="$PREFIX/bin:$PATH"
mkdir -p "$SRC" "$BUILD" "$LOGS"

STAMP_WANT=$(cd "$HERE" && cat $(ls | grep -v test-qemu.sh | sort) | sha256sum | cut -c1-16)	# the toolchain's inputs (not its tests)
if [ "$1" != --force ] && [ -f "$PREFIX/.dsix-stamp" ] && [ "$(cat "$PREFIX/.dsix-stamp")" = "$STAMP_WANT" ]; then
	echo "toolchain up to date: $PREFIX ($STAMP_WANT)"; exit 0
fi
rm -rf "$PREFIX" "$BUILD"; mkdir -p "$PREFIX" "$BUILD"

step() { echo; echo "== $* ($(date +%H:%M:%S))"; }
run() {	# log-name command...: the output goes to the log; on failure, its first errors and last lines
	_l=$LOGS/$1.log; shift
	if ! "$@" > "$_l" 2>&1; then
		echo "FAILED: $* (log $_l). First errors:"; grep -n -m 20 -E "error|Error [0-9]|undefined reference|No such file" "$_l" || true
		echo "Last lines:"; tail -60 "$_l"; exit 1
	fi
}
fetch() {	# file sha256 url...
	_n=$1; _f=$SRC/$1; _sum=$2; shift 2
	if [ ! -s "$_f" ]; then
		for _u; do
			echo "downloading $_u"
			curl -fL --connect-timeout 20 --retry 3 --retry-delay 5 -o "$_f.part" "$_u" && { mv "$_f.part" "$_f"; break; }
			rm -f "$_f.part"
		done
		[ -s "$_f" ] || { echo "could not download $1"; exit 1; }
	fi
	_got=$(sha256sum "$_f" | cut -d' ' -f1)
	if [ -n "$_sum" ]; then
		[ "$_got" = "$_sum" ] || { echo "$_n: sha256 $_got, expected $_sum"; exit 1; }
	else
		echo "sha256 $_n $_got (not pinned in versions.sh)"
	fi
}
unpack() {	# archive dir: unpack once into $SRC/dir
	[ -d "$SRC/$2" ] || tar -xf "$SRC/$1" -C "$SRC"
	[ -d "$SRC/$2" ] || { echo "$1 did not unpack to $2"; exit 1; }
}

step "sources"
fetch binutils-$BINUTILS_V.tar.xz "$BINUTILS_SHA256" $BINUTILS_URLS
fetch gcc-$GCC_V.tar.xz "$GCC_SHA256" $GCC_URLS
fetch uClibc-ng-$UCLIBC_V.tar.xz "$UCLIBC_SHA256" $UCLIBC_URLS
fetch elf2flt-$ELF2FLT_V.tar.gz "$ELF2FLT_SHA256" $ELF2FLT_URLS
fetch linux-$LINUX_V.tar.xz "$LINUX_SHA256" $LINUX_URLS
unpack binutils-$BINUTILS_V.tar.xz binutils-$BINUTILS_V
unpack gcc-$GCC_V.tar.xz gcc-$GCC_V
unpack elf2flt-$ELF2FLT_V.tar.gz elf2flt-$ELF2FLT_V
# the DSi kernel's syscall table: from the DSLinux tree if it is here, else only that file from upstream (blobless fetch)
CALLS=$SRC/calls-2.6.14.S
if [ ! -s "$CALLS" ]; then
	if [ -f "$DSIX_ROOT/work/dslinux/$DSLINUX_CALLS" ]; then
		cp "$DSIX_ROOT/work/dslinux/$DSLINUX_CALLS" "$CALLS"
	else
		rm -rf "$SRC/dslinux-calls"; git init -q "$SRC/dslinux-calls"
		git -C "$SRC/dslinux-calls" fetch -q --depth 1 --filter=blob:none "$DSLINUX_URL" "$DSLINUX_COMMIT"
		git -C "$SRC/dslinux-calls" checkout -q FETCH_HEAD -- "$DSLINUX_CALLS"
		cp "$SRC/dslinux-calls/$DSLINUX_CALLS" "$CALLS"; rm -rf "$SRC/dslinux-calls"
	fi
fi

step "binutils $BINUTILS_V"
mkdir -p "$BUILD/binutils" && cd "$BUILD/binutils"
run binutils-configure "$SRC/binutils-$BINUTILS_V/configure" --target=$TARGET --prefix="$PREFIX" --with-sysroot="$SYSROOT" \
	--disable-nls --disable-werror --disable-multilib --disable-gdb --disable-gdbserver --disable-sim --disable-gprofng \
	--disable-plugins --without-zstd --enable-deterministic-archives
run binutils-make make -j$JOBS MAKEINFO=true
run binutils-install make install MAKEINFO=true

step "elf2flt $ELF2FLT_V"
rm -rf "$BUILD/elf2flt"; cp -a "$SRC/elf2flt-$ELF2FLT_V" "$BUILD/elf2flt"; cd "$BUILD/elf2flt"
[ -x configure ] || run elf2flt-autoreconf autoreconf -fi
B=$BUILD/binutils
EXTRA_LIBS="-lz -ldl"
[ -f "$B/libsframe/.libs/libsframe.a" ] && EXTRA_LIBS="$B/libsframe/.libs/libsframe.a $EXTRA_LIBS"
run elf2flt-configure ./configure --target=$TARGET --prefix="$PREFIX" \
	--with-bfd-include-dir="$B/bfd" --with-binutils-include-dir="$SRC/binutils-$BINUTILS_V/include" \
	--with-libbfd="$B/bfd/.libs/libbfd.a" --with-libiberty="$B/libiberty/libiberty.a" --disable-werror LIBS="$EXTRA_LIBS"
run elf2flt-make make -j$JOBS
run elf2flt-install make install
[ -x "$PREFIX/bin/$TARGET-elf2flt" ] && [ -x "$PREFIX/bin/$TARGET-flthdr" ] || { echo "elf2flt not installed"; exit 1; }

step "kernel headers $LINUX_V, for the 2.6.14 kernel"
unpack linux-$LINUX_V.tar.xz linux-$LINUX_V
run headers make -C "$SRC/linux-$LINUX_V" ARCH=arm INSTALL_HDR_PATH="$SYSROOT/usr" headers_install
run oabi-headers python3 "$HERE/oabi-headers.py" "$CALLS" "$SYSROOT/usr/include/asm/unistd.h"; cat "$LOGS/oabi-headers.log"

GCC_COMMON="--target=$TARGET --prefix=$PREFIX --with-sysroot=$SYSROOT --with-cpu=arm946e-s --with-float=soft --with-mode=arm
	--disable-shared --enable-static --disable-threads --disable-tls --disable-multilib --disable-nls --disable-libssp
	--disable-libgomp --disable-libquadmath --disable-libatomic --disable-libsanitizer --disable-libitm --disable-libvtv
	--disable-decimal-float --disable-lto --without-isl --without-zstd --disable-bootstrap --enable-checking=release"

step "gcc $GCC_V, first pass (C, no C library)"
mkdir -p "$BUILD/gcc1" && cd "$BUILD/gcc1"
run gcc1-configure "$SRC/gcc-$GCC_V/configure" $GCC_COMMON --enable-languages=c --without-headers --with-newlib
run gcc1-make make -j$JOBS all-gcc all-target-libgcc MAKEINFO=true
run gcc1-install make install-gcc install-target-libgcc MAKEINFO=true

step "uClibc-ng $UCLIBC_V (old-ABI system calls)"
rm -rf "$BUILD/uclibc"; tar -xf "$SRC/uClibc-ng-$UCLIBC_V.tar.xz" -C "$BUILD"; mv "$BUILD/uClibc-ng-$UCLIBC_V" "$BUILD/uclibc"
cd "$BUILD/uclibc"
run patch-uclibc sh "$HERE/patch-uclibc.sh" .; cat "$LOGS/patch-uclibc.log"
U="ARCH=arm CROSS_COMPILE=$TARGET- KERNEL_HEADERS=$SYSROOT/usr/include"
run uclibc-defconfig make $U defconfig
while IFS= read -r l; do	# each line of uclibc.config replaces defconfig's line for that option
	case "$l" in
	[A-Z]*=*) k=${l%%=*} ;;
	"# "[A-Z]*" is not set") k=${l#\# }; k=${k%% *} ;;
	*) continue ;;
	esac
	sed -i "/^$k=/d;/^# $k is not set/d" .config
	echo "$l" >> .config
done < "$HERE/uclibc.config"
sed -i '/^KERNEL_HEADERS=/d;/^CROSS_COMPILER_PREFIX=/d' .config
printf 'KERNEL_HEADERS="%s"\nCROSS_COMPILER_PREFIX="%s-"\n' "$SYSROOT/usr/include" $TARGET >> .config
yes "" | make $U oldconfig > "$LOGS/uclibc-oldconfig.log" 2>&1
for want in "CONFIG_ARM_EABI=y" "UCLIBC_FORMAT_FLAT=y" "# ARCH_USE_MMU is not set" "UCLIBC_HAS_SOFT_FLOAT=y"; do
	grep -qx "$want" .config || { echo "uClibc-ng .config: expected \"$want\""; grep -n "EABI\|FORMAT\|MMU\|SHARED\|FLOAT\|FPU\|THREADS" .config; exit 1; }
done
grep -n "PIC" .config || true
if grep -E "^(DOPIC|HAVE_SHARED|UCLIBC_HAS_THREADS|UCLIBC_HAS_TLS|UCLIBC_USE_TIME64)=y" .config; then echo "uClibc-ng .config: PIC, shared libraries, threads, TLS or time64 still on"; exit 1; fi
cp .config "$LOGS/uclibc.config"
if ! make -k -j$JOBS $U PREFIX="$SYSROOT" all > "$LOGS/uclibc-make.log" 2>&1; then	# -k: every file that fails, in one go
	echo "uClibc-ng did not build. Errors:"; grep -E "error:|\*\*\* \[" "$LOGS/uclibc-make.log" | sort -u | head -60; exit 1
fi
run uclibc-install make $U PREFIX="$SYSROOT" install
L=$SYSROOT/usr/lib
[ -f "$L/libc.a" ] || { echo "no libc.a in $L"; exit 1; }
# no EABI system call may be left: every swi/svc must carry an old-ABI number (0x900000-0x9fffff)
$TARGET-objdump -d "$L/libc.a" > "$LOGS/libc-disassembly.txt"
gawk '/file format/ { obj = $1 } /^[0-9a-f]+ <.*>:$/ { fn = $2 } $0 ~ /\t(svc|swi)[ \t]/ { n++; v = $NF; sub(/^#/, "", v); x = strtonum(v)
	if (x < 0x900000 || x > 0x9fffff) { bad++; print "EABI or unknown system call in " obj " " fn ": " $0 } }
	END { printf "libc.a: %d system call instructions, %d not old-ABI\n", n, bad; exit (bad > 0 || n < 50) }' "$LOGS/libc-disassembly.txt" ||
	{ echo "libc.a still makes EABI system calls (above): see patch-uclibc.sh. Details:"
	  mkdir -p "$BUILD/bad" && cd "$BUILD/bad" && $TARGET-ar x "$L/libc.a" sigrestorer.os vfork.os 2>/dev/null
	  $TARGET-objdump -dr sigrestorer.os vfork.os 2>&1 | head -60
	  grep -n "sigreturn\|vfork" "$SYSROOT/usr/include/bits/sysnum.h" "$SYSROOT/usr/include/asm/unistd.h" | head
	  cd "$BUILD/uclibc" && sed -n '30,90p' libc/sysdeps/linux/arm/sigrestorer.S
	  grep -n "SYS_ify\|include" libc/sysdeps/linux/arm/sysdep.h | head -20
	  exit 1; }
# our crt1: an 8-byte aligned stack, both stack layouts (dsix_start.S); uClibc-ng's is kept as crt1-uclibc.o
mv "$L/crt1.o" "$L/crt1-uclibc.o"
$TARGET-gcc -c "$HERE/dsix_start.S" -o "$L/crt1.o"

step "gcc $GCC_V, final (C, C++)"
mkdir -p "$BUILD/gcc2" && cd "$BUILD/gcc2"
run gcc2-configure "$SRC/gcc-$GCC_V/configure" $GCC_COMMON --enable-languages=c,c++ --enable-__cxa_atexit \
	--disable-libstdcxx-pch --enable-clocale=generic --disable-libstdcxx-verbose
run gcc2-make make -j$JOBS all-gcc all-target-libgcc MAKEINFO=true
run gcc2-install make install-gcc install-target-libgcc MAKEINFO=true
CXX=yes
if make -j$JOBS all-target-libstdc++-v3 MAKEINFO=true > "$LOGS/libstdcxx-make.log" 2>&1 &&
   make install-target-libstdc++-v3 MAKEINFO=true > "$LOGS/libstdcxx-install.log" 2>&1; then
	echo "libstdc++: built"
else
	CXX=no; echo "libstdc++ did not build (C++ disabled; $LOGS/libstdcxx-make.log):"; grep -n -m 10 "error" "$LOGS/libstdcxx-make.log" || true
	tail -30 "$LOGS/libstdcxx-make.log"
fi

step "wrappers and a first program"
for w in gcc g++; do
	[ $w = g++ ] && [ $CXX = no ] && continue
	cat > "$PREFIX/bin/dsix-$w" <<EOW
#!/bin/sh
# $w for DSi programs (docs/TOOLCHAIN.md): ARM946E-S, EABI soft float, flat binaries (bFLT) loaded into RAM, for the 2.6.14 kernel.
# DSIX_STACK: the program's stack size in bytes (default 16384).
exec "\$(dirname "\$0")/$TARGET-$w" -mcpu=arm946e-s -marm "\$@" -Wl,-elf2flt="-r -s \${DSIX_STACK:-16384}"
EOW
	chmod +x "$PREFIX/bin/dsix-$w"
done
T=$BUILD/first; mkdir -p "$T"
printf '#include <stdio.h>\nint main(void) { printf("hello %%d %%.3f %%lld\\n", 42, 3.25, 1LL << 40); return 0; }\n' > "$T/hello.c"
run first-program dsix-gcc -O2 "$T/hello.c" -o "$T/hello"
head -c 4 "$T/hello" | grep -q bFLT || { echo "dsix-gcc did not make a flat binary"; file "$T/hello"; exit 1; }
$TARGET-flthdr "$T/hello"
cat > "$PREFIX/dsix-toolchain.txt" <<EOI
dsix modern userland toolchain (docs/TOOLCHAIN.md), built $(date -u +%Y-%m-%d) from dsix $(git -C "$DSIX_ROOT" rev-parse --short HEAD 2>/dev/null)
target   $TARGET (ARM946E-S, EABI soft float, flat binaries, old-ABI system calls for Linux 2.6.14)
gcc      $GCC_V (C$( [ $CXX = yes ] && echo ", C++"))
binutils $BINUTILS_V
elf2flt  $ELF2FLT_V
uClibc-ng $UCLIBC_V
headers  Linux $LINUX_V, edited for 2.6.14
EOI
echo "$STAMP_WANT" > "$PREFIX/.dsix-stamp"
cat "$PREFIX/dsix-toolchain.txt"
echo "done: $PREFIX/bin/dsix-gcc"
