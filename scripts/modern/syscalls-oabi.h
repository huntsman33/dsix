
/* ---- added by scripts/modern/patch-uclibc.sh (docs/TOOLCHAIN.md) ------------------------------------------------------------
 * System calls for the DSi's 2.6.14 kernel, which only understands old-ABI calls: "swi #0x900000+n" with the arguments in r0-r6
 * (r4-r6 are the 5th to 7th). These replace the EABI calls ("swi 0" with the number in r7) whatever the code above chose. */
#ifndef __ASSEMBLER__
#undef INTERNAL_SYSCALL_RAW
#undef INTERNAL_SYSCALL_NCS
#define __DSIX_T_0()
#define __DSIX_T_1(a) int __t0 = (int) (a);
#define __DSIX_T_2(a, b) __DSIX_T_1(a) int __t1 = (int) (b);
#define __DSIX_T_3(a, b, c) __DSIX_T_2(a, b) int __t2 = (int) (c);
#define __DSIX_T_4(a, b, c, d) __DSIX_T_3(a, b, c) int __t3 = (int) (d);
#define __DSIX_T_5(a, b, c, d, e) __DSIX_T_4(a, b, c, d) int __t4 = (int) (e);
#define __DSIX_T_6(a, b, c, d, e, f) __DSIX_T_5(a, b, c, d, e) int __t5 = (int) (f);
#define __DSIX_T_7(a, b, c, d, e, f, g) __DSIX_T_6(a, b, c, d, e, f) int __t6 = (int) (g);
#define __DSIX_R_0
#define __DSIX_R_1 __r0 = __t0;
#define __DSIX_R_2 __DSIX_R_1 __r1 = __t1;
#define __DSIX_R_3 __DSIX_R_2 __r2 = __t2;
#define __DSIX_R_4 __DSIX_R_3 __r3 = __t3;
#define __DSIX_R_5 __DSIX_R_4 __r4 = __t4;
#define __DSIX_R_6 __DSIX_R_5 __r5 = __t5;
#define __DSIX_R_7 __DSIX_R_6 __r6 = __t6;
#define __DSIX_REGS									\
	register int __r0 __asm__ ("r0"), __r1 __asm__ ("r1"), __r2 __asm__ ("r2"),	\
		__r3 __asm__ ("r3"), __r4 __asm__ ("r4"), __r5 __asm__ ("r5"), __r6 __asm__ ("r6")
/* the number is a constant: it goes in the instruction */
#define INTERNAL_SYSCALL_RAW(name, err, nr, args...)					\
  ({ __DSIX_T_##nr(args) __DSIX_REGS; __DSIX_R_##nr					\
     __asm__ __volatile__ ("swi	%7	@ syscall " #name				\
	: "+r" (__r0) : "r" (__r1), "r" (__r2), "r" (__r3), "r" (__r4), "r" (__r5), "r" (__r6),	\
	  "i" ((name) | 0x900000) : "memory");						\
     (int) __r0; })
/* the number is only known at run time: the kernel's indirect call sys_syscall (113), r0 = number, r1-r6 = arguments.
 * uClibc-ng routes most calls through here with constant numbers, which take the direct call instead (__builtin_choose_expr
 * compiles only the branch it picks, so the "i" constraint never sees a variable). */
#define __DSIX_S_0
#define __DSIX_S_1 __r1 = __t0;
#define __DSIX_S_2 __DSIX_S_1 __r2 = __t1;
#define __DSIX_S_3 __DSIX_S_2 __r3 = __t2;
#define __DSIX_S_4 __DSIX_S_3 __r4 = __t3;
#define __DSIX_S_5 __DSIX_S_4 __r5 = __t4;
#define __DSIX_S_6 __DSIX_S_5 __r6 = __t5;
#define __DSIX_SYSCALL_INDIRECT(number, nr, args...)					\
  ({ int __n = (int) (number) | 0x900000; __DSIX_T_##nr(args) __DSIX_REGS; __DSIX_S_##nr	\
     __r0 = __n;									\
     __asm__ __volatile__ ("swi	#0x900071	@ sys_syscall"				\
	: "+r" (__r0) : "r" (__r1), "r" (__r2), "r" (__r3), "r" (__r4), "r" (__r5), "r" (__r6)	\
	: "memory");									\
     (int) __r0; })
#ifdef __cplusplus	/* no __builtin_choose_expr in C++ */
#define INTERNAL_SYSCALL_NCS(number, err, nr, args...) __DSIX_SYSCALL_INDIRECT (number, nr, ##args)
#else
#define INTERNAL_SYSCALL_NCS(number, err, nr, args...)					\
  __builtin_choose_expr (__builtin_constant_p (number),				\
	INTERNAL_SYSCALL_RAW (number, err, nr, ##args),					\
	__DSIX_SYSCALL_INDIRECT (number, nr, ##args))
#endif
#endif
