/* uname() for the DSi's 2.6.14 kernel (docs/TOOLCHAIN.md): that kernel was built with the old ARM ABI, which rounds every structure
 * up to a multiple of 4 bytes, so it writes 392 bytes for its 390-byte struct new_utsname. Let it write into a buffer of that size
 * and copy what fits. Replaces uClibc-ng's libc/sysdeps/linux/common/uname.c. */
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <string.h>

int uname(struct utsname *buf)
{
	char k[6 * 65 + 8] __attribute__((aligned(8)));
	int r = INLINE_SYSCALL(uname, 1, k);
	if (r == 0)
		memcpy(buf, k, sizeof(*buf) < sizeof(k) ? sizeof(*buf) : sizeof(k));
	return r;
}
libc_hidden_def(uname)
