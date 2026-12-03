/* syscall(number, ...) for the DSi's 2.6.14 kernel (docs/TOOLCHAIN.md): replaces uClibc-ng's syscall-eabi.S, which puts the number
 * in r7 and makes an EABI call ("swi 0") that this kernel does not understand. The number is only known at run time, and an
 * old-ABI call carries it in the instruction, so this goes through the kernel's indirect call sys_syscall (OABI 113):
 * r0 = 0x900000 + number, r1-r6 = the six arguments. */
	.syntax unified
	.arm
	.text
	.align	2
	.global	syscall
	.type	syscall, %function
syscall:
	.fnstart
	mov	ip, sp
	push	{r4, r5, r6, lr}
	.save	{r4, r5, r6, lr}
	ldm	ip, {r4, r5, r6}	@ arguments 4-6 from the caller's stack
	orr	r0, r0, #0x900000
	swi	#0x900071		@ sys_syscall
	pop	{r4, r5, r6, lr}
	cmn	r0, #4096
	bxcc	lr
	b	__syscall_error
	.fnend
	.size	syscall, . - syscall
	.section .note.GNU-stack,"",%progbits
