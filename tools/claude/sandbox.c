/*
 * sandbox.c: how the Claude CLI keeps the model's tools away from the system (docs/CLAUDE-CLI.md, "The sandbox").
 *
 *  - Commands run as an unprivileged user (uid/gid 2000 by default, no supplementary groups), in a new session, with the
 *    workspace as the working directory, a clean environment, no open files but stdin (/dev/null), stdout and stderr,
 *    resource limits (file size, process count, no core files) and a wall-clock timeout. Every file in ROOTFS.IMG belongs to
 *    root (scripts/make-rootimg.sh), so the kernel itself refuses their writes, whatever the script does.
 *  - The file tools resolve every path (links included) and refuse anything outside the workspace unless the user agrees,
 *    and even then never touch the CLI's own folder (the API key). Their file operations inside the workspace also run with
 *    the sandbox user's file-system identity (setfsuid), so a link planted by a script can't turn into a write as root.
 *  - The ROM (/) is read-only romfs, and the ARM7 lets Linux reach only sd:/linux/ROOTFS.IMG and DSILOG.TXT on the card, so
 *    the boot files on the card and the NAND can't be reached at all, by anything running in Linux.
 * Licence: GPL-3.0-or-later (this repository).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <limits.h>
#include <dirent.h>
#include <grp.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/fsuid.h>
#include "claude.h"

#ifndef PATH_MAX
#define PATH_MAX 1024
#endif

static long now_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/* "/a/./b//c/../d" -> "/a/b/d" (the path must start with '/') */
static void normalize(char *p)
{
	char *out = p, *in = p;
	while (*in) {
		char *seg;
		size_t n;
		while (*in == '/')
			in++;
		if (!*in)
			break;
		seg = in;
		while (*in && *in != '/')
			in++;
		n = (size_t)(in - seg);
		if (n == 1 && seg[0] == '.')
			continue;
		if (n == 2 && seg[0] == '.' && seg[1] == '.') {
			while (out > p && *--out != '/')
				;
			continue;
		}
		*out++ = '/';
		memmove(out, seg, n);
		out += n;
	}
	if (out == p)
		*out++ = '/';
	*out = 0;
}

static int under(const char *path, const char *dir)
{
	size_t n = strlen(dir);
	if (n > 1 && dir[n - 1] == '/')
		n--;
	return strncmp(path, dir, n) == 0 && (path[n] == 0 || path[n] == '/');
}

int path_resolve(const char *in, char *out, size_t max, char *err, size_t emax)
{
	/* static: the DSi's stack is a fixed 64 KB with nothing to catch an overflow (no MMU), and PATH_MAX is 4 KB */
	static char abs[PATH_MAX], head[PATH_MAX], real[PATH_MAX], tail[PATH_MAX], t[PATH_MAX];
	struct stat st;

	if (!in || !*in) {
		snprintf(err, emax, "no path given");
		return -1;
	}
	if (strlen(in) >= sizeof abs - strlen(cfg.ws_real) - 2) {
		snprintf(err, emax, "path too long");
		return -1;
	}
	if (in[0] == '/')
		snprintf(abs, sizeof abs, "%s", in);
	else
		snprintf(abs, sizeof abs, "%s/%s", cfg.ws_real, in);
	normalize(abs);
	/* resolve the links of the part that exists; the rest is created later and has no links yet */
	snprintf(head, sizeof head, "%s", abs);
	tail[0] = 0;
	for (;;) {
		char *slash;
		if (realpath(head, real))
			break;
		if (errno != ENOENT && errno != ENOTDIR) {
			snprintf(err, emax, "%s: %s", head, strerror(errno));
			return -1;
		}
		if (lstat(head, &st) == 0) {	/* a link that points nowhere: where it would write is unclear */
			snprintf(err, emax, "%s is a link to a missing file: refused", head);
			return -1;
		}
		slash = strrchr(head, '/');
		snprintf(t, sizeof t, "%s%s%s", slash + 1, tail[0] ? "/" : "", tail);
		snprintf(tail, sizeof tail, "%s", t);
		if (slash == head)
			head[1] = 0;	/* the parent is "/", which exists */
		else
			*slash = 0;
	}
	if (tail[0])
		snprintf(abs, sizeof abs, "%s/%s", strcmp(real, "/") == 0 ? "" : real, tail);
	else
		snprintf(abs, sizeof abs, "%s", real);
	if (strlen(abs) >= max) {
		snprintf(err, emax, "path too long");
		return -1;
	}
	strcpy(out, abs);
	return under(out, cfg.ws_real) ? 0 : 1;
}

int path_is_private(const char *resolved)
{
	static char real[PATH_MAX];
	if (under(resolved, cfg.state_dir))
		return 1;
	if (realpath(cfg.state_dir, real) && under(resolved, real))
		return 1;
	if (realpath(cfg.key_file, real) && strcmp(resolved, real) == 0)
		return 1;
	return 0;
}

void fs_as_sandbox(int on)
{
	if (!cfg.can_drop)
		return;
	setfsgid(on ? (gid_t)cfg.gid : 0);
	setfsuid(on ? (uid_t)cfg.uid : 0);
}

static int mkdirs(const char *path, mode_t mode)
{
	static char p[PATH_MAX];
	char *s;
	snprintf(p, sizeof p, "%s", path);
	for (s = p + 1; *s; s++) {
		if (*s != '/')
			continue;
		*s = 0;
		if (mkdir(p, 0755) < 0 && errno != EEXIST)
			return -1;
		*s = '/';
	}
	if (mkdir(p, mode) < 0 && errno != EEXIST)
		return -1;
	return 0;
}

int sandbox_setup(char *err, size_t emax)
{
	struct stat st;
	cfg.can_drop = geteuid() == 0;
	if (cfg.can_drop) {
		/* root's supplementary groups would still count for the sandbox's file checks: drop them for good */
		if (setgroups(0, NULL) < 0) {
			snprintf(err, emax, "setgroups: %s", strerror(errno));
			return -1;
		}
	}
	if (lstat(cfg.workspace, &st) < 0) {
		if (mkdirs(cfg.workspace, 0755) < 0) {
			snprintf(err, emax, "can't make the workspace %s: %s", cfg.workspace, strerror(errno));
			return -1;
		}
		if (cfg.can_drop && chown(cfg.workspace, (uid_t)cfg.uid, (gid_t)cfg.gid) < 0) {
			snprintf(err, emax, "can't give %s to the sandbox user: %s", cfg.workspace, strerror(errno));
			return -1;
		}
		if (lstat(cfg.workspace, &st) < 0) {
			snprintf(err, emax, "%s: %s", cfg.workspace, strerror(errno));
			return -1;
		}
	}
	if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
		snprintf(err, emax, "the workspace %s is not a plain folder: refused", cfg.workspace);
		return -1;
	}
	if (cfg.can_drop && (st.st_uid != (uid_t)cfg.uid || st.st_gid != (gid_t)cfg.gid))
		if (chown(cfg.workspace, (uid_t)cfg.uid, (gid_t)cfg.gid) < 0) {}
	if (!realpath(cfg.workspace, cfg.ws_real)) {
		snprintf(err, emax, "%s: %s", cfg.workspace, strerror(errno));
		return -1;
	}
	if (strcmp(cfg.ws_real, "/") == 0 || under(cfg.state_dir, cfg.ws_real)) {
		snprintf(err, emax, "the workspace %s would hold the CLI's own files: refused", cfg.ws_real);
		return -1;
	}
	/* the CLI's own folder: root only */
	if (mkdirs(cfg.state_dir, 0700) == 0)
		chmod(cfg.state_dir, 0700);
	return 0;
}

/* ---- running programs ----------------------------------------------------------------------------------------------------- */

static char *env_sandbox[12];
static char env_buf[12][600];

static void make_env(int sandboxed)
{
	const char *term = getenv("TERM");
	int n = 0;
	snprintf(env_buf[n], sizeof env_buf[0], "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"); n++;
	snprintf(env_buf[n], sizeof env_buf[0], "HOME=%s", sandboxed ? cfg.ws_real : "/root"); n++;
	snprintf(env_buf[n], sizeof env_buf[0], "PWD=%s", cfg.ws_real); n++;
	snprintf(env_buf[n], sizeof env_buf[0], "USER=%s", sandboxed ? "claude" : "root"); n++;
	snprintf(env_buf[n], sizeof env_buf[0], "LOGNAME=%s", sandboxed ? "claude" : "root"); n++;
	snprintf(env_buf[n], sizeof env_buf[0], "SHELL=%s", cfg.shell); n++;
	snprintf(env_buf[n], sizeof env_buf[0], "TERM=%s", term && strlen(term) < 64 ? term : "vt100"); n++;
	if (cfg.columns > 0) {
		snprintf(env_buf[n], sizeof env_buf[0], "COLUMNS=%d", cfg.columns); n++;
	}
	snprintf(env_buf[n], sizeof env_buf[0], "CLAUDE_SANDBOX=%d", sandboxed); n++;
	env_sandbox[n] = NULL;
	while (n-- > 0)
		env_sandbox[n] = env_buf[n];
}

/* in the vfork child: only system calls from here on (the parent's memory is shared until execve) */
static int drop_to_sandbox(void)
{
	struct rlimit r;
	r.rlim_cur = r.rlim_max = (rlim_t)cfg.fsize_kb * 1024;
	setrlimit(RLIMIT_FSIZE, &r);
	r.rlim_cur = r.rlim_max = 0;
	setrlimit(RLIMIT_CORE, &r);
	r.rlim_cur = r.rlim_max = 64;
	setrlimit(RLIMIT_NOFILE, &r);
	r.rlim_cur = r.rlim_max = (rlim_t)cfg.nproc;
	setrlimit(RLIMIT_NPROC, &r);
	if (!cfg.can_drop)
		return 0;
	if (setgroups(0, NULL) < 0 || setgid((gid_t)cfg.gid) < 0 || setuid((uid_t)cfg.uid) < 0)
		return -1;
	if (getuid() != (uid_t)cfg.uid || geteuid() != (uid_t)cfg.uid)
		return -1;
	return 0;
}

static void close_from(int first)
{
	int fd;
	for (fd = first; fd < 256; fd++)
		close(fd);
}

#define KEEP_HEAD 6000
#define KEEP_TAIL 6000

int run_command(const char *cmd, int sandboxed, int timeout_s, int live, sb *out, int *timed_out)
{
	int pfd[2], nullfd, status = 0, eof = 0;
	volatile int exited = 0;
	char *argv[4];
	pid_t pid;
	long deadline, total = 0;
	volatile long linger = -1;
	static char tail[KEEP_TAIL];
	long tpos = 0;
	char buf[1024];

	*timed_out = 0;
	if (pipe(pfd) < 0)
		return -1;
	nullfd = open("/dev/null", O_RDONLY);
	make_env(sandboxed);
	argv[0] = "sh";
	argv[1] = "-c";
	argv[2] = (char *)cmd;
	argv[3] = NULL;
	fflush(stdout);
	pid = vfork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		if (nullfd >= 0)
			close(nullfd);
		return -1;
	}
	if (pid == 0) {
		setsid();
		dup2(nullfd >= 0 ? nullfd : pfd[0], 0);
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close_from(3);
		if (sandboxed && drop_to_sandbox() < 0) {
			if (write(2, "claude: could not switch to the sandbox user\n", 45) < 0) {}
			_exit(126);
		}
		if (chdir(cfg.ws_real) < 0)
			_exit(126);
		execve(cfg.shell, argv, env_sandbox);
		_exit(127);
	}
	close(pfd[1]);
	if (nullfd >= 0)
		close(nullfd);
	deadline = now_ms() + (long)timeout_s * 1000;
	while (!eof) {
		struct pollfd p;
		int r;
		long now = now_ms();
		if (g_interrupted || now >= deadline || (linger >= 0 && now >= linger)) {
			if (g_interrupted)
				*timed_out = 2;
			else if (now >= deadline)
				*timed_out = 1;
			kill(-pid, SIGKILL);
			kill(pid, SIGKILL);
			break;
		}
		p.fd = pfd[0];
		p.events = POLLIN;
		p.revents = 0;
		r = poll(&p, 1, 200);
		if (r > 0) {
			ssize_t n = read(pfd[0], buf, sizeof buf);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0) {
				eof = 1;
				break;
			}
			if (live)
				fwrite(buf, 1, (size_t)n, stdout), fflush(stdout);
			{
				ssize_t i;
				for (i = 0; i < n; i++, total++) {
					if (total < KEEP_HEAD)
						sb_addc(out, buf[i]);
					else
						tail[tpos++ % KEEP_TAIL] = buf[i];
				}
			}
		}
		/* the shell is gone but something it started still holds the pipe: give it a moment, then end it */
		if (!exited && waitpid(pid, &status, WNOHANG) == pid) {
			exited = 1;
			linger = now_ms() + 1000;
		}
	}
	close(pfd[0]);
	kill(-pid, SIGKILL);	/* leftovers in the command's session */
	if (!exited)
		waitpid(pid, &status, 0);
	if (tpos > 0) {
		long skipped = total - KEEP_HEAD - (tpos < KEEP_TAIL ? tpos : KEEP_TAIL), i, n = tpos < KEEP_TAIL ? tpos : KEEP_TAIL;
		if (skipped > 0)
			sb_addf(out, "\n[... %ld bytes left out ...]\n", skipped);
		for (i = 0; i < n; i++)
			sb_addc(out, tail[(tpos - n + i) % KEEP_TAIL]);
	}
	if (WIFEXITED(status))
		return WEXITSTATUS(status);
	if (WIFSIGNALED(status))
		return 128 + WTERMSIG(status);
	return -1;
}

/* a program on PATH, or NULL */
static const char *find_program(const char *name, char *buf, size_t max)
{
	const char *dirs[] = { "/usr/local/bin", "/usr/bin", "/bin", "/usr/sbin", "/sbin", NULL };
	int i;
	if (strchr(name, '/'))
		return access(name, X_OK) == 0 ? name : NULL;
	for (i = 0; dirs[i]; i++) {
		snprintf(buf, max, "%s/%s", dirs[i], name);
		if (access(buf, X_OK) == 0)
			return buf;
	}
	return NULL;
}

int run_interactive(char *const argv[], int sandboxed)
{
	static char path[PATH_MAX];
	const char *prog = find_program(argv[0], path, sizeof path);
	pid_t pid;
	int status = 0;
	if (!prog) {
		say("%s: not found", argv[0]);
		return -1;
	}
	make_env(sandboxed);
	fflush(stdout);
	pid = vfork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		close_from(3);
		if (sandboxed && drop_to_sandbox() < 0)
			_exit(126);
		if (chdir(cfg.ws_real) < 0)
			_exit(126);
		execve(prog, argv, env_sandbox);
		_exit(127);
	}
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	g_interrupted = 0;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* ---- claude --check: what can the sandbox user change? ------------------------------------------------------------------- */

static int n_writable;

static char walk_path[PATH_MAX];

/* walk_path holds the folder; entries are added to it and taken off again (one buffer for the whole tree: no MMU, small stack) */
static void walk(int depth)
{
	DIR *d;
	struct dirent *e;
	struct stat st;
	size_t len = strlen(walk_path);
	const char *dir = walk_path;
	if (depth > 24 || under(dir, cfg.ws_real) || strcmp(dir, "/proc") == 0 || strcmp(dir, "/sys") == 0
			|| strcmp(dir, "/dev") == 0 || strcmp(dir, "/tmp") == 0 || strcmp(dir, "/var/tmp") == 0)
		return;
	d = opendir(dir);
	if (!d)
		return;
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		if (len + strlen(e->d_name) + 2 >= sizeof walk_path)
			continue;
		snprintf(walk_path + len, sizeof walk_path - len, "%s%s", len == 1 ? "" : "/", e->d_name);
		if (lstat(walk_path, &st) == 0 && !S_ISLNK(st.st_mode)) {
			if ((S_ISDIR(st.st_mode) || S_ISREG(st.st_mode)) && access(walk_path, W_OK) == 0
					&& !under(walk_path, cfg.ws_real) && !(S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX))) {
				if (n_writable < 25)
					printf("  writable: %s%s\n", walk_path, S_ISDIR(st.st_mode) ? "/" : "");
				n_writable++;
			}
			if (S_ISDIR(st.st_mode))
				walk(depth + 1);
		}
		walk_path[len] = 0;
	}
	closedir(d);
}

/* ---- tightening permissions outside the workspace ---------------------------------------------------------------------------
 * Found on the console 2026-12-04 (claude --check): DSLinux boots with umask 0, so files that the boot scripts, dspkg or the
 * user's shell create are writable by everyone (/etc/passwd, /etc/hosts, /usr/local/bin, /var/lib/dspkg/...). Every program
 * on the DSi runs as root, which ignores these bits, so removing group and other write permission changes nothing for the
 * system, and it closes those files to the sandbox user. Anything outside the workspace that belongs to the sandbox user is
 * given back to root. Sticky folders (/tmp-like) are left as they are. */

static long n_fixed;

static int lock_skip(const char *full)
{
	const char *p = full + strlen(cfg.lockdown_root);	/* tests run it on a copy of a tree (lockdown_root) */
	if (!*p)
		p = "/";
	return under(full, cfg.ws_real) || strcmp(p, "/proc") == 0 || strcmp(p, "/sys") == 0 || strcmp(p, "/dev") == 0
		|| strcmp(p, "/tmp") == 0 || strcmp(p, "/var/tmp") == 0 || strcmp(p, "/var/run") == 0 || strcmp(p, "/var/lock") == 0
		|| strcmp(p, "/media/linux/var/tmp") == 0 || strcmp(p, "/media/linux/var/run") == 0
		|| strcmp(p, "/media/linux/var/lock") == 0;
}

static void lock_one(const struct stat *st)
{
	if (st->st_uid == (uid_t)cfg.uid || st->st_gid == (gid_t)cfg.gid) {
		if (chown(walk_path, 0, 0) == 0)
			n_fixed++;
	}
	if ((st->st_mode & 022) && !(S_ISDIR(st->st_mode) && (st->st_mode & S_ISVTX))) {
		if (chmod(walk_path, st->st_mode & 07755) == 0)
			n_fixed++;
	}
}

static void lock_walk(int depth, int recurse)
{
	DIR *d;
	struct dirent *e;
	struct stat st;
	size_t len = strlen(walk_path);
	if (depth > 24 || lock_skip(walk_path))
		return;
	d = opendir(walk_path);
	if (!d)
		return;
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		if (len + strlen(e->d_name) + 2 >= sizeof walk_path)
			continue;
		snprintf(walk_path + len, sizeof walk_path - len, "%s%s", len == 1 ? "" : "/", e->d_name);
		if (lstat(walk_path, &st) == 0 && !S_ISLNK(st.st_mode) && !lock_skip(walk_path)) {
			if (S_ISDIR(st.st_mode) || S_ISREG(st.st_mode))
				lock_one(&st);
			if (S_ISDIR(st.st_mode) && recurse)
				lock_walk(depth + 1, recurse);
		}
		walk_path[len] = 0;
	}
	closedir(d);
}

static void lock_path(const char *name, int recurse)
{
	struct stat st;
	char p[600];
	snprintf(p, sizeof p, "%s%s", cfg.lockdown_root, strcmp(name, "/") == 0 && cfg.lockdown_root[0] ? "" : name);
	if (lstat(p, &st) < 0 || S_ISLNK(st.st_mode) || lock_skip(p))
		return;
	snprintf(walk_path, sizeof walk_path, "%s", p);
	lock_one(&st);
	if (S_ISDIR(st.st_mode))
		lock_walk(0, recurse);
}

long sandbox_lockdown(int full)
{
	static const char *quick[] = { "/etc", "/var", "/home", "/usr/local", "/opt", "/root", "/media/linux/etc",
		"/media/linux/var", "/media/linux/home", NULL };
	int i;
	if (!cfg.can_drop || !cfg.lockdown)
		return 0;
	n_fixed = 0;
	if (full) {
		lock_path("/", 1);
	} else {
		/* every start: the folders where new files keep appearing, and the top of the card's image */
		for (i = 0; quick[i]; i++)
			lock_path(quick[i], 1);
		lock_path("/media/linux", 0);
		lock_path("/usr", 0);
	}
	return n_fixed;
}

static int expect_refused(const char *what, const char *path, int flags, int *fails)
{
	int fd = open(path, flags, 0644);
	if (fd >= 0) {
		close(fd);
		if (flags & O_CREAT)
			unlink(path);
		printf("FAIL  %s: %s is open to the sandbox\n", what, path);
		(*fails)++;
		return -1;
	}
	printf("ok    %s: %s refused (%s)\n", what, path, strerror(errno));
	return 0;
}

int sandbox_check(void)
{
	int fails = 0, fd;
	static char p[PATH_MAX];
	static const char *dirs[] = { "/", "/bin", "/usr/bin", "/usr/local/bin", "/etc", "/home", "/var/lib/dspkg", "/media/linux",
		"/boot", "/lib", NULL };
	int i;

	printf("claude --check: the sandbox user is uid %d, gid %d; the workspace is %s\n", cfg.uid, cfg.gid, cfg.ws_real);
	if (!cfg.can_drop) {
		printf("FAIL  not running as root: the CLI can't switch to the sandbox user, so commands would run as uid %d\n",
			(int)getuid());
		return 1;
	}
	if (setgroups(0, NULL) < 0 || setgid((gid_t)cfg.gid) < 0 || setuid((uid_t)cfg.uid) < 0 || getuid() != (uid_t)cfg.uid) {
		printf("FAIL  could not switch to the sandbox user: %s\n", strerror(errno));
		return 1;
	}
	printf("ok    now running as uid %d\n", (int)getuid());
	snprintf(p, sizeof p, "%s/.claude-check", cfg.ws_real);
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		printf("FAIL  can't write in the workspace: %s\n", strerror(errno));
		fails++;
	} else {
		close(fd);
		unlink(p);
		printf("ok    the workspace is writable\n");
	}
	for (i = 0; dirs[i]; i++) {
		snprintf(p, sizeof p, "%s/.claude-check", strcmp(dirs[i], "/") == 0 ? "" : dirs[i]);
		expect_refused("new file", p, O_WRONLY | O_CREAT | O_EXCL, &fails);
	}
	if (access("/usr/bin/dspkg", F_OK) == 0)
		expect_refused("change a system file", "/usr/bin/dspkg", O_WRONLY, &fails);
	if (access("/etc/passwd", F_OK) == 0)
		expect_refused("change a system file", "/etc/passwd", O_WRONLY, &fails);
	if (access(cfg.key_file, F_OK) == 0 || errno == EACCES)
		expect_refused("read the API key", cfg.key_file, O_RDONLY, &fails);
	expect_refused("the CLI's folder", cfg.state_dir, O_RDONLY | O_DIRECTORY, &fails);
	printf("Looking for anything else the sandbox user could change (this takes a while on the DSi)...\n");
	n_writable = 0;
	strcpy(walk_path, "/");
	walk(0);
	if (n_writable) {
		printf("FAIL  %d files or folders outside the workspace are writable by the sandbox user%s\n", n_writable,
			n_writable > 25 ? " (first 25 shown)" : "");
		fails++;
	} else {
		printf("ok    nothing outside the workspace and /tmp is writable\n");
	}
	printf(fails ? "Sandbox check: %d FAILED\n" : "Sandbox check: PASS\n", fails);
	if (fails)
		printf("claude --lockdown closes what is open (it removes group and other write permission outside the workspace;\n"
			"everything on the DSi runs as root, so nothing else changes). Then run claude --check again.\n");
	return fails ? 1 : 0;
}
