/* crt1.o for the modern toolchain (docs/TOOLCHAIN.md): the program's entry point, used instead of uClibc-ng's.
 *
 * The DSi's 2.6.14 kernel starts a flat binary with sp pointing at argc, and on ARM it also puts pointers to argv and envp on the
 * stack: [argc][argv][envp][argv[0]...][0][envp[0]...][0]. It aligns sp to 4 bytes only. EABI code needs an 8-byte aligned stack
 * (doubles and long longs on the stack, va_arg), so this aligns it before anything else runs, then calls
 *   __uClibc_main(main, argc, argv, _init, _fini, rtld_fini = 0, stack_end)
 * as uClibc-ng's own crt1 does. Both stack layouts are accepted: argv is the pointer on the stack when it points just past the
 * envp slot, else the array right after argc (newer kernels' layout without the pointers). */
	.syntax unified
	.arm
	.text
	.align	2
	.global	_start
	.type	_start, %function
_start:
	.fnstart
	.cantunwind
	mov	fp, #0
	mov	lr, #0
	ldr	r1, [sp]		@ argc
	ldr	r2, [sp, #4]		@ argv, if the kernel put the pointer there
	add	r3, sp, #12
	cmp	r2, r3
	addne	r2, sp, #4		@ no pointers: argv follows argc
	mov	ip, sp			@ stack_end
	bic	sp, sp, #7		@ AAPCS: 8-byte aligned stack
	sub	sp, sp, #16		@ three stack arguments, the stack kept 8-byte aligned
	ldr	r3, =_fini
	str	r3, [sp]		@ app_fini
	mov	r0, #0
	str	r0, [sp, #4]		@ rtld_fini: none (static)
	str	ip, [sp, #8]		@ stack_end
	ldr	r0, =main
	ldr	r3, =_init		@ app_init
	bl	__uClibc_main
	b	.			@ not reached
	.fnend
	.size	_start, . - _start
	.ltorg

	/* the start of the initialised data, as glibc and uClibc-ng's crt1 define it */
	.data
	.align	2
	.global	__data_start
__data_start:
	.long	0
	.weak	data_start
	data_start = __data_start
	.section .note.GNU-stack,"",%progbits
