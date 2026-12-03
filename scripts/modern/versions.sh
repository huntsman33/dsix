# The modern userland toolchain (docs/TOOLCHAIN.md): what it is built from. Sourced by build-toolchain.sh.
# Each SHA256 is checked when set; an empty one is printed by the first build so it can be pinned here.
TARGET=arm-dsix-uclinux-uclibcgnueabi
BINUTILS_V=2.42
BINUTILS_URLS="https://ftp.gnu.org/gnu/binutils/binutils-$BINUTILS_V.tar.xz https://ftpmirror.gnu.org/gnu/binutils/binutils-$BINUTILS_V.tar.xz"
BINUTILS_SHA256=
GCC_V=15.2.0
GCC_URLS="https://ftp.gnu.org/gnu/gcc/gcc-$GCC_V/gcc-$GCC_V.tar.xz https://ftpmirror.gnu.org/gnu/gcc/gcc-$GCC_V/gcc-$GCC_V.tar.xz"
GCC_SHA256=
UCLIBC_V=1.0.57
UCLIBC_URLS="https://downloads.uclibc-ng.org/releases/$UCLIBC_V/uClibc-ng-$UCLIBC_V.tar.xz"
UCLIBC_SHA256=
ELF2FLT_V=2024.02
ELF2FLT_URLS="https://github.com/uclinux-dev/elf2flt/archive/refs/tags/v$ELF2FLT_V.tar.gz"
ELF2FLT_SHA256=
# Kernel headers for uClibc-ng only (structures and syscall numbers). 4.4 predates the time64 syscalls; scripts/modern/oabi-headers.py
# then removes every syscall the DSi's 2.6.14 kernel does not have, taken from its own table (DSLinux calls.S).
LINUX_V=4.4.302
LINUX_URLS="https://cdn.kernel.org/pub/linux/kernel/v4.x/linux-$LINUX_V.tar.xz https://mirrors.edge.kernel.org/pub/linux/kernel/v4.x/linux-$LINUX_V.tar.xz"
LINUX_SHA256=
# the DSi kernel's syscall table (the same upstream commit as scripts/fetch-deps.sh)
DSLINUX_URL=https://github.com/ipwndev/DSLinux.git
DSLINUX_COMMIT=74f4eda53860ca989335ad441bbf098b6dd6835b
DSLINUX_CALLS=linux-2.6.x/arch/arm/kernel/calls.S
