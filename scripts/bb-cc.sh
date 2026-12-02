#!/bin/sh
# The C compiler for scripts/build-busybox.sh (copied to out/bb/cc.sh, run in the build container): the final link of BusyBox becomes a
# flat binary (-Wl,-elf2flt); that link runs ld with -r, which refuses --gc-sections, so that flag is dropped there. Other links
# (BusyBox's partial links with -r) and all compiles go through unchanged.
case " $* " in
*" -o busybox_unstripped "*)
	for a; do
		shift
		[ "$a" = "-Wl,--gc-sections" ] || set -- "$@" "$a"
	done
	exec /work/tools/ucfront-gcc arm-linux-elf-gcc "$@" -Wl,-elf2flt ;;
esac
# BusyBox's TLS code (networking/tls*.c) builds TLS messages as structs of bytes and takes sizeof() of them. This old ARM ABI rounds
# every struct up to a multiple of 4 bytes, so the 71-byte ClientHello went out as 72 with a stray zero, and servers answered
# "decode error" (alert 50; GitHub on the DSi, 2026-12-02). -mstructure-size-boundary=8 keeps byte structs at their real size.
# Only these files get it: no struct whose size it changes crosses into code built without it.
case " $* " in
*" networking/tls"*".c "*) exec /work/tools/ucfront-gcc arm-linux-elf-gcc "$@" -mstructure-size-boundary=8 ;;
esac
exec /work/tools/ucfront-gcc arm-linux-elf-gcc "$@"
