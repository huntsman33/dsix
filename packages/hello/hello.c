/* hello: the first dspkg package (docs/DSPKG.md). Prints a greeting and where it came from. */
#include <stdio.h>
#include <sys/utsname.h>

int main(int argc, char **argv)
{
	struct utsname u;
	if (uname(&u) == 0)
		printf("Hello from %s %s on the DSi, installed by dspkg!\n", u.sysname, u.release);
	else
		printf("Hello from the DSi, installed by dspkg!\n");
	if (argc > 1)
		printf("(and hello, %s)\n", argv[1]);
	return 0;
}
