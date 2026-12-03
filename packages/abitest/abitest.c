/* abitest: checks that a program built with the modern toolchain (docs/TOOLCHAIN.md) and the DSi's Linux 2.6.14 kernel agree.
 * The toolchain compiles EABI code, the kernel is old-ABI (OABI): uClibc-ng was adapted for that (scripts/modern/patch-uclibc.sh),
 * and this exercises each part of the adaptation: system calls with 0-6 arguments, 64-bit arguments (pread64, ftruncate64, lseek64),
 * the structures whose layout differs between the ABIs (stat64, flock64, epoll_event, utsname, statfs), vfork+exec, signals, the
 * 8-byte stack alignment EABI needs (crt1), soft float and 64-bit arithmetic, malloc, sockets, time.
 * Prints one line per check and a summary; the exit status is the number of failed checks. Optional: "abitest -n HOST" also
 * resolves HOST and connects to it on port 443 (needs Wi-Fi). "abitest -v" prints more detail.
 * Source: packages/abitest/ (dspkg install abitest). CI runs it under qemu-arm, which treats old-ABI calls like an old kernel does; the console run is the real test. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>

static int passed, failed, verbose;
static int ctor_ran;
static __attribute__((constructor)) void ctor(void) { ctor_ran = 1; }	/* .init_array, run by __uClibc_main */
static char tmpdir[64];

static int skipped;

/* a check that can't run on this kernel (its configuration left the feature out): reported, not counted as a failure */
static void skip(const char *name, const char *why)
{
	printf("%-12s SKIP  %s\n", name, why);
	fflush(stdout);
	skipped++;
}

static void result(const char *name, int ok, const char *fmt, ...)
{
	char detail[200] = "";
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(detail, sizeof detail, fmt, ap);
	va_end(ap);
	printf("%-12s %s  %s\n", name, ok ? "PASS" : "FAIL", detail);
	fflush(stdout);
	if (ok) passed++; else failed++;
}

/* --- the stack: EABI wants 8-byte alignment at every call; the 2.6.14 kernel gives 4 (crt1 fixes it) --- */
static __attribute__((noinline)) int stack_aligned(void)
{
	double d[1];
	__asm__ volatile("" : : "r"(d) : "memory");
	register uintptr_t sp __asm__("sp");
	return ((uintptr_t)d & 7) == 0 && (sp & 7) == 0;
}

static __attribute__((noinline)) double sum_va(int n, ...)
{
	va_list ap;
	double s = 0;
	va_start(ap, n);
	for (int i = 0; i < n; i++) {
		s += va_arg(ap, double);
		s += (double)va_arg(ap, long long);
	}
	va_end(ap);
	return s;
}

static void t_stack(void)
{
	result("stack", stack_aligned(), "8-byte aligned in a called function");
	double s = sum_va(3, 1.5, 10LL, 2.25, 1LL << 40, -0.75, -3LL);
	result("varargs", s == 1.5 + 10 + 2.25 + 1099511627776.0 - 0.75 - 3, "doubles and long longs through va_arg: %.2f", s);
	char buf[96];
	snprintf(buf, sizeof buf, "%d %.3f %lld %llx %e %s", 42, 3.25, -1234567890123LL, 0xfedcba9876ULL, 1e-7, "ok");
	result("printf", !strcmp(buf, "42 3.250 -1234567890123 fedcba9876 1.000000e-07 ok"), "\"%s\"", buf);
}

/* --- arithmetic: libgcc's soft float and 64-bit division, libm --- */
static void t_math(void)
{
	volatile double a = 2.0, b = 1e10;
	volatile long long x = 1000000000000LL, y = 7;
	volatile unsigned long long u = 0xffffffffffffffffULL;
	double r = sqrt(a), l = log(b), p = pow(a, 0.5), si = sin(1.0);
	int ok = fabs(r - 1.41421356237) < 1e-9 && fabs(l - 23.0258509299) < 1e-9 && fabs(p - r) < 1e-12 && fabs(si - 0.8414709848) < 1e-9;
	result("float", ok, "sqrt2=%.9f ln1e10=%.6f sin1=%.9f", r, l, si);
	ok = x / y == 142857142857LL && x % y == 1 && u / 3 == 0x5555555555555555ULL && (long long)(-x) / y == -142857142857LL;
	result("int64", ok, "1e12/7=%lld rem %lld", x / y, x % y);
	float f = 0.1f;
	for (int i = 0; i < 9; i++) f += 0.1f;
	result("float32", fabsf(f - 1.0f) < 1e-6f, "0.1f*10 = %.7f", f);
}

/* --- files: stat64 layout, 64-bit offsets, truncate --- */
static void t_files(void)
{
	char path[96], buf[64];
	snprintf(path, sizeof path, "%s/abitest.%d", tmpdir, (int)getpid());
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0640);
	if (fd < 0) { result("open", 0, "%s: %s", path, strerror(errno)); return; }
	static char block[4096];
	memset(block, 'x', sizeof block);
	size_t total = 0;
	for (int i = 0; i < 30; i++) total += write(fd, block, sizeof block);
	total += write(fd, "tail", 4);
	result("write", total == 30 * 4096 + 4, "%u bytes", (unsigned)total);

	time_t now = time(NULL);
	struct stat st;
	int r = fstat(fd, &st);
	int ok = r == 0 && st.st_size == 122884 && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0640 && st.st_nlink == 1 &&
		st.st_uid == getuid() && llabs((long long)st.st_mtime - (long long)now) < 3600 && st.st_blksize > 0 && st.st_blocks >= 8;
	result("fstat", ok, "size %lld mode %o nlink %u uid %u mtime %+lld s blksize %ld blocks %lld", (long long)st.st_size,
	       (unsigned)st.st_mode, (unsigned)st.st_nlink, (unsigned)st.st_uid, (long long)st.st_mtime - (long long)now,
	       (long)st.st_blksize, (long long)st.st_blocks);
	struct stat st2;
	r = stat(path, &st2);
	result("stat", r == 0 && st2.st_size == st.st_size && st2.st_ino == st.st_ino && st2.st_dev == st.st_dev,
	       "ino %llu dev %llx", (unsigned long long)st2.st_ino, (unsigned long long)st2.st_dev);
	r = lstat(tmpdir, &st2);
	result("lstat", r == 0 && S_ISDIR(st2.st_mode), "%s is a directory", tmpdir);

	r = pwrite(fd, "PREAD64", 7, 70001);
	memset(buf, 0, sizeof buf);
	ssize_t n = pread(fd, buf, 7, 70001);
	ok = r == 7 && n == 7 && !memcmp(buf, "PREAD64", 7);
	n = pread(fd, buf, 4, 122880);
	ok = ok && n == 4 && !memcmp(buf, "tail", 4);
	result("pread64", ok, "64-bit offsets in registers");
	off_t o = lseek(fd, -4, SEEK_END);
	n = read(fd, buf, 4);
	result("lseek64", o == 122880 && n == 4 && !memcmp(buf, "tail", 4), "end-4 = %lld", (long long)o);
	r = ftruncate(fd, 5000);
	fstat(fd, &st);
	result("ftruncate", r == 0 && st.st_size == 5000, "size %lld", (long long)st.st_size);

	struct flock fl = { .l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 100, .l_len = 50 };
	r = fcntl(fd, F_SETLK, &fl);
	struct flock q = { .l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 0, .l_len = 0 };
	int r2 = fcntl(fd, F_GETLK, &q);	/* our own lock: reported as unlocked */
	result("fcntl-lock", r == 0 && r2 == 0 && q.l_type == F_UNLCK, "F_SETLK %d F_GETLK %d (type %d)", r, r2, q.l_type);
	close(fd);

	DIR *d = opendir(tmpdir);
	int found = 0;
	struct dirent *e;
	const char *base = strrchr(path, '/') + 1;
	while (d && (e = readdir(d)))
		if (!strcmp(e->d_name, base)) found = 1;
	if (d) closedir(d);
	result("readdir", found, "found %s in %s", base, tmpdir);
	r = rename(path, strcat(strcpy(buf, path), ".2"));
	ok = r == 0 && unlink(buf) == 0 && access(buf, F_OK) != 0;
	result("rename", ok, "rename, unlink");

	/* not tmpdir: /tmp is often ramfs, which reports 0 blocks. /usr is a real file system on the DSi (the ext2 ROOTFS.IMG) */
	struct statfs sf;
	const char *fs = access("/usr", F_OK) == 0 ? "/usr" : "/";
	r = statfs(fs, &sf);
	result("statfs", r == 0 && sf.f_bsize > 0 && sf.f_blocks > 0 && sf.f_bfree <= sf.f_blocks,
	       "%s: type %lx bsize %ld blocks %llu free %llu", fs, (unsigned long)sf.f_type, (long)sf.f_bsize,
	       (unsigned long long)sf.f_blocks, (unsigned long long)sf.f_bfree);
}

/* --- processes: vfork + exec (no fork without an MMU), wait, pipes --- */
static void t_process(const char *self)
{
	int p[2];
	if (pipe(p)) { result("pipe", 0, "%s", strerror(errno)); return; }
	pid_t pid = vfork();
	if (pid == 0) {
		dup2(p[1], 1);
		execlp(self, self, "-child", (char *)0);	/* argv[0] is a bare name when run from PATH */
		_exit(127);
	}
	close(p[1]);
	char buf[64] = "";
	ssize_t n = read(p[0], buf, sizeof buf - 1);
	close(p[0]);
	int status = -1;
	pid_t w = waitpid(pid, &status, 0);
	if (n > 0) buf[n] = 0;
	result("vfork+exec", pid > 0 && w == pid && WIFEXITED(status) && WEXITSTATUS(status) == 42 && !strncmp(buf, "child", 5),
	       "pid %d exit %d said \"%.5s\"", (int)pid, WIFEXITED(status) ? WEXITSTATUS(status) : -1, n > 0 ? buf : "");
	result("getpid", getpid() > 1 && getppid() >= 1 && syscall(SYS_getpid) == getpid(), "pid %d ppid %d, syscall() agrees",
	       (int)getpid(), (int)getppid());
}

/* --- signals: handler, sigreturn, setjmp --- */
static volatile sig_atomic_t got;
static sigjmp_buf jb;
static void on_usr1(int sig) { got = sig; }
static void on_alarm(int sig) { (void)sig; siglongjmp(jb, 7); }

static void t_signals(void)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_usr1;
	sigaction(SIGUSR1, &sa, NULL);
	volatile double before = 1.25;
	raise(SIGUSR1);
	result("signal", got == SIGUSR1 && before == 1.25, "handler ran, state kept after sigreturn");
	sa.sa_handler = on_alarm;
	sigaction(SIGALRM, &sa, NULL);
	int r = sigsetjmp(jb, 1);
	if (r == 0) {
		struct itimerval it = { { 0, 0 }, { 0, 20000 } };
		setitimer(ITIMER_REAL, &it, NULL);
		for (volatile unsigned long i = 0; i < 4000000000UL; i++)
			;
	}
	result("timer", r == 7, "setitimer, SIGALRM, siglongjmp");
	sigset_t s;
	sigemptyset(&s);
	sigprocmask(SIG_BLOCK, NULL, &s);
	result("sigprocmask", !sigismember(&s, SIGALRM), "mask restored by siglongjmp");
}

/* --- time --- */
static void t_time(void)
{
	struct timeval tv;
	struct timespec ts, mono;
	int r1 = gettimeofday(&tv, NULL), r2 = clock_gettime(CLOCK_REALTIME, &ts), r3 = clock_gettime(CLOCK_MONOTONIC, &mono);
	time_t t = time(NULL);
	int ok = r1 == 0 && r2 == 0 && llabs((long long)tv.tv_sec - (long long)t) <= 1 && llabs((long long)ts.tv_sec - (long long)t) <= 1;
	result("time", ok, "time %lld, gettimeofday %lld.%06ld", (long long)t, (long long)tv.tv_sec, (long)tv.tv_usec);
	struct timespec d = { 0, 30 * 1000 * 1000 }, m2;
	nanosleep(&d, NULL);
	clock_gettime(CLOCK_MONOTONIC, &m2);
	long ms = (m2.tv_sec - mono.tv_sec) * 1000 + (m2.tv_nsec - mono.tv_nsec) / 1000000;
	result("monotonic", r3 == 0 && ms >= 25 && ms < 2000, "nanosleep 30 ms took %ld ms", ms);
}

/* --- memory --- */
static void t_memory(void)
{
	void *p[64];
	int ok = 1;
	for (int i = 0; i < 64; i++) {
		p[i] = malloc(1000 + i * 100);
		if (!p[i]) { ok = 0; break; }
		memset(p[i], i, 1000 + i * 100);
	}
	for (int i = 0; ok && i < 64; i++)
		if (((unsigned char *)p[i])[999] != i || ((uintptr_t)p[i] & 7)) ok = 0;
	for (int i = 0; i < 64; i++) free(p[i]);
	char *big = malloc(1 << 20);
	if (big) { memset(big, 1, 1 << 20); big = realloc(big, 1536 * 1024); }
	ok = ok && big && big[(1 << 20) - 1] == 1;
	free(big);
	result("malloc", ok, "64 small blocks (8-byte aligned), 1 MB grown to 1.5 MB");
}

/* --- structures whose size or layout differs between the ABIs --- */
static void t_structs(void)
{
	struct { struct utsname u; unsigned char guard[8]; } x;
	memset(x.guard, 0xa5, sizeof x.guard);
	int r = uname(&x.u);
	int ok = r == 0 && !strcmp(x.u.sysname, "Linux") && x.guard[0] == 0xa5 && x.guard[1] == 0xa5;
	result("uname", ok, "%s %s %s (no overrun)", x.u.sysname, x.u.release, x.u.machine);

	int ep = epoll_create(4);
	int p[2];
	ok = ep >= 0 && pipe(p) == 0;
	if (ok) {
		struct epoll_event ev = { .events = EPOLLIN }, out[2];
		ev.data.u64 = 0x1122334455667788ULL;
		ok = epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &ev) == 0 && write(p[1], "e", 1) == 1;
		int n = ok ? epoll_wait(ep, out, 2, 1000) : -1;
		ok = ok && n == 1 && out[0].data.u64 == 0x1122334455667788ULL && (out[0].events & EPOLLIN);
		result("epoll", ok, "n %d data %llx (sizeof %u)", n, n == 1 ? (unsigned long long)out[0].data.u64 : 0ULL,
		       (unsigned)sizeof(struct epoll_event));
		close(p[0]); close(p[1]); close(ep);
	} else if (ep < 0 && errno == ENOSYS)
		skip("epoll", "not in this kernel (CONFIG_EPOLL is off)");
	else
		result("epoll", 0, "epoll_create: %s", strerror(errno));
}

/* --- sockets: UDP over loopback; optional DNS + TCP connect --- */
static void t_sockets(const char *host)
{
	int a = socket(AF_INET, SOCK_DGRAM, 0), b = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in sa = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	socklen_t len = sizeof sa;
	int ok = a >= 0 && b >= 0 && bind(a, (struct sockaddr *)&sa, sizeof sa) == 0 && getsockname(a, (struct sockaddr *)&sa, &len) == 0;
	char buf[16] = "";
	const char *step = "socket/bind";
	if (ok) {
		struct timeval tv = { 2, 0 };
		step = "setsockopt";
		ok = setsockopt(a, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0;
		if (ok) { step = "sendto"; ok = sendto(b, "udp!", 4, 0, (struct sockaddr *)&sa, sizeof sa) == 4; }
		if (ok) { step = "recv"; ok = recv(a, buf, sizeof buf, 0) == 4 && !memcmp(buf, "udp!", 4); }
	}
	result("udp", ok, "loopback port %d%s%s%s%s", ntohs(sa.sin_port), ok ? "" : ": ", ok ? "" : step, ok ? "" : ": ",
	       ok ? "" : strerror(errno));
	if (a >= 0) close(a);
	if (b >= 0) close(b);
	if (!host) return;
	struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *res = NULL;
	int r = getaddrinfo(host, "443", &hints, &res);
	char ip[32] = "?";
	if (r == 0) inet_ntop(AF_INET, &((struct sockaddr_in *)res->ai_addr)->sin_addr, ip, sizeof ip);
	result("dns", r == 0, "%s -> %s%s", host, ip, r ? gai_strerror(r) : "");
	if (r) return;
	int s = socket(AF_INET, SOCK_STREAM, 0);
	r = connect(s, res->ai_addr, res->ai_addrlen);
	result("tcp", r == 0, "connect %s:443%s%s", ip, r ? ": " : "", r ? strerror(errno) : "");
	close(s);
	freeaddrinfo(res);
}

int main(int argc, char **argv)
{
	const char *host = NULL;
	if (argc > 1 && !strcmp(argv[1], "-child")) {
		printf("child\n");
		return 42;
	}
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-v")) verbose = 1;
		else if (!strcmp(argv[i], "-n") && i + 1 < argc) host = argv[++i];
		else { fprintf(stderr, "usage: abitest [-v] [-n HOST]\n"); return 2; }
	}
	const char *t = getenv("TMPDIR");
	snprintf(tmpdir, sizeof tmpdir, "%s", t && *t ? t : "/tmp");
	printf("abitest: modern toolchain (GCC %d.%d, uClibc-ng %d.%d.%d) on the running kernel\n", __GNUC__, __GNUC_MINOR__,
	       __UCLIBC_MAJOR__, __UCLIBC_MINOR__, __UCLIBC_SUBLEVEL__);
	if (verbose)
		printf("sizeof: stat %u flock %u epoll_event %u utsname %u statfs %u\n", (unsigned)sizeof(struct stat),
		       (unsigned)sizeof(struct flock), (unsigned)sizeof(struct epoll_event), (unsigned)sizeof(struct utsname),
		       (unsigned)sizeof(struct statfs));
	result("constructor", ctor_ran, "static constructors ran before main");
	t_stack();
	t_math();
	t_memory();
	t_time();
	t_files();
	t_structs();
	t_signals();
	t_process(argv[0]);
	t_sockets(host);
	if (skipped)
		printf("abitest: %d passed, %d failed, %d skipped\n", passed, failed, skipped);
	else
		printf("abitest: %d passed, %d failed\n", passed, failed);
	return failed;
}
