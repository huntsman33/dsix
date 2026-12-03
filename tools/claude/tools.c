/*
 * tools.c: the tools Claude can call from the DSi (docs/CLAUDE-CLI.md, "Tools").
 *
 *  bash                         Anthropic's bash tool: one command in a fresh hush shell, as the sandbox user, in the workspace
 *  str_replace_based_edit_tool  Anthropic's text editor tool: view, create, str_replace, insert (workspace only, unless the
 *                               user agrees to a path outside it)
 *  system_command               ours: a command as root, outside the sandbox; the user is asked every time
 *
 * Licence: GPL-3.0-or-later (this repository).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include "claude.h"

#ifndef PATH_MAX
#define PATH_MAX 1024
#endif

#define MAX_FILE (1024L * 1024)		/* the largest file the editor tool reads or writes */
#define VIEW_CHARS 12000		/* what one "view" returns at most */

void tools_declare(jv *tools)
{
	jv *t, *schema, *props, *p, *req;

	t = jpush(tools, jnew(J_OBJ));
	jadd(t, "type", jnew_str("bash_20250124"));
	jadd(t, "name", jnew_str("bash"));

	t = jpush(tools, jnew(J_OBJ));
	jadd(t, "type", jnew_str("text_editor_20250728"));
	jadd(t, "name", jnew_str("str_replace_based_edit_tool"));
	jadd(t, "max_characters", jnew_num(VIEW_CHARS));

	t = jpush(tools, jnew(J_OBJ));
	jadd(t, "name", jnew_str("system_command"));
	jadd(t, "description", jnew_str(
		"Run one shell command as root OUTSIDE the sandbox (working directory: the workspace). The user sees the command and "
		"your reason and must approve it every time, so use it only when the task really needs it, for example installing a "
		"package with dspkg or reading a system log, never for work the bash tool can do in the workspace."));
	schema = jadd(t, "input_schema", jnew(J_OBJ));
	jadd(schema, "type", jnew_str("object"));
	props = jadd(schema, "properties", jnew(J_OBJ));
	p = jadd(props, "command", jnew(J_OBJ));
	jadd(p, "type", jnew_str("string"));
	jadd(p, "description", jnew_str("The command, run with the shell's -c"));
	p = jadd(props, "reason", jnew(J_OBJ));
	jadd(p, "type", jnew_str("string"));
	jadd(p, "description", jnew_str("One short sentence for the user: why this needs to run outside the sandbox"));
	req = jadd(schema, "required", jnew(J_ARR));
	jpush(req, jnew_str("command"));
	jpush(req, jnew_str("reason"));
	jadd(schema, "additionalProperties", jnew_bool(0));
	jadd(t, "strict", jnew_bool(1));
}

static jv *errf(int *is_error, const char *fmt, const char *a, const char *b)
{
	char m[600];
	snprintf(m, sizeof m, fmt, a ? a : "", b ? b : "");
	*is_error = 1;
	return jnew_str(m);
}

/* ---- bash and system_command ----------------------------------------------------------------------------------------------- */

static jv *command_result(int code, int timed_out, sb *out)
{
	sb r;
	sb_init(&r);
	if (out->len)
		sb_add(&r, out->p, out->len);
	else
		sb_adds(&r, "(no output)");
	if (timed_out == 1)
		sb_addf(&r, "\n[stopped: the command took longer than %d s]", cfg.cmd_timeout);
	else if (timed_out == 2)
		sb_adds(&r, "\n[stopped by the user (Ctrl-C)]");
	else if (code != 0)
		sb_addf(&r, "\n[exit code %d]", code);
	{
		jv *v = jnew_strn(r.p ? r.p : "", r.len);
		sb_free(&r);
		return v;
	}
}

static void show_command(const char *prefix, const char *cmd)
{
	out_flush();
	printf("%s", prefix);
	fwrite(cmd, 1, strlen(cmd), stdout);
	putchar('\n');
	fflush(stdout);
}

static jv *tool_bash(const jv *in, int *is_error)
{
	const char *cmd = jstr(in, "command");
	sb out;
	int code, to;
	jv *v;
	jv *rs = jget(in, "restart");
	if (rs && rs->type == J_TRUE)
		return jnew_str("The shell was restarted. (Every command runs in a fresh shell in the workspace anyway.)");
	if (!cmd || !*cmd)
		return errf(is_error, "no command given%s%s", NULL, NULL);
	show_command("$ ", cmd);
	if (!cfg.approve_auto) {
		int c = ask_user("Run it? (y)es (n)o (a)lways this session", "yna");
		if (c == 'a') {
			cfg.approve_auto = 1;
		} else if (c != 'y') {
			*is_error = 1;
			return jnew_str("The user declined to run this command.");
		}
	}
	sb_init(&out);
	code = run_command(cmd, 1, cfg.cmd_timeout, 1, &out, &to);
	if (code < 0) {
		sb_free(&out);
		return errf(is_error, "could not start the shell %s%s", cfg.shell, NULL);
	}
	v = command_result(code, to, &out);
	if (code != 0 || to)
		*is_error = 0;	/* a failing command is a normal result the model should read */
	sb_free(&out);
	return v;
}

static jv *tool_system(const jv *in, int *is_error)
{
	const char *cmd = jstr(in, "command"), *why = jstr(in, "reason");
	sb out;
	int code, to, c;
	jv *v;
	if (!cmd || !*cmd)
		return errf(is_error, "no command given%s%s", NULL, NULL);
	out_flush();
	printf("!! Claude wants to run this as ROOT, outside the sandbox:\n");
	show_command("# ", cmd);
	if (why && *why)
		printf("   why: %s\n", why);
	c = ask_user("Allow it? (y)es (n)o", "yn");
	if (c != 'y') {
		*is_error = 1;
		return jnew_str("The user declined to run this command outside the sandbox.");
	}
	sb_init(&out);
	code = run_command(cmd, 0, cfg.cmd_timeout, 1, &out, &to);
	if (code < 0) {
		sb_free(&out);
		return errf(is_error, "could not start the shell %s%s", cfg.shell, NULL);
	}
	v = command_result(code, to, &out);
	sb_free(&out);
	return v;
}

/* ---- the text editor tool -------------------------------------------------------------------------------------------------- */

static char *read_file(const char *path, long *len, char *err, size_t emax)
{
	int fd = open(path, O_RDONLY);
	struct stat st;
	char *buf;
	long got = 0;
	if (fd < 0) {
		snprintf(err, emax, "%s: %s", path, strerror(errno));
		return NULL;
	}
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, emax, "%s is not a regular file", path);
		close(fd);
		return NULL;
	}
	if (st.st_size > MAX_FILE) {
		snprintf(err, emax, "%s is %ld bytes: larger than the editor's limit (%ld); use the bash tool (head, sed -n)", path,
			(long)st.st_size, MAX_FILE);
		close(fd);
		return NULL;
	}
	buf = malloc((size_t)st.st_size + 1);
	if (!buf) {
		snprintf(err, emax, "out of memory");
		close(fd);
		return NULL;
	}
	while (got < (long)st.st_size) {
		ssize_t n = read(fd, buf + got, (size_t)(st.st_size - got));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		got += n;
	}
	close(fd);
	buf[got] = 0;
	*len = got;
	return buf;
}

static int write_file(const char *path, const char *data, size_t len, char *err, size_t emax)
{
	static char tmp[PATH_MAX];
	char *slash;
	struct stat st;
	mode_t mode = 0644;
	int fd;
	size_t done = 0;

	if (stat(path, &st) == 0) {
		if (!S_ISREG(st.st_mode)) {
			snprintf(err, emax, "%s is not a regular file", path);
			return -1;
		}
		mode = st.st_mode & 07777;
	} else if (len >= 2 && data[0] == '#' && data[1] == '!') {
		mode = 0755;	/* a new script: ready to run */
	} else if (len > 0 && strlen(path) > 3 && strcmp(path + strlen(path) - 3, ".sh") == 0) {
		mode = 0755;
	}
	slash = strrchr(path, '/');
	snprintf(tmp, sizeof tmp, "%.*s/.%s.tmp", (int)(slash - path), path, slash + 1);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, mode);
	if (fd < 0) {
		snprintf(err, emax, "can't write %s: %s", path, strerror(errno));
		return -1;
	}
	while (done < len) {
		ssize_t n = write(fd, data + done, len - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			snprintf(err, emax, "writing %s: %s", path, strerror(n < 0 ? errno : ENOSPC));
			close(fd);
			unlink(tmp);
			return -1;
		}
		done += (size_t)n;
	}
	fchmod(fd, mode);
	fsync(fd);
	if (close(fd) < 0 || rename(tmp, path) < 0) {
		snprintf(err, emax, "can't write %s: %s", path, strerror(errno));
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int make_parents(const char *path)
{
	static char p[PATH_MAX];
	char *s;
	snprintf(p, sizeof p, "%s", path);
	s = strrchr(p, '/');
	if (!s || s == p)
		return 0;
	*s = 0;
	for (s = p + 1; *s; s++) {
		if (*s != '/')
			continue;
		*s = 0;
		if (mkdir(p, 0755) < 0 && errno != EEXIST)
			return -1;
		*s = '/';
	}
	if (mkdir(p, 0755) < 0 && errno != EEXIST)
		return -1;
	return 0;
}

static int count_lines(const char *s, long len)
{
	int n = 0;
	long i;
	for (i = 0; i < len; i++)
		if (s[i] == '\n')
			n++;
	if (len > 0 && s[len - 1] != '\n')
		n++;
	return n;
}

static jv *view_dir(const char *path, int *is_error)
{
	DIR *d = opendir(path);
	struct dirent *e;
	struct stat st;
	sb r;
	static char p[PATH_MAX];
	int n = 0;
	jv *v;
	if (!d)
		return errf(is_error, "%s: %s", path, strerror(errno));
	sb_init(&r);
	sb_addf(&r, "Files in %s:\n", path);
	while ((e = readdir(d)) != NULL && n < 300) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		snprintf(p, sizeof p, "%s/%s", path, e->d_name);
		if (lstat(p, &st) < 0)
			continue;
		if (S_ISDIR(st.st_mode))
			sb_addf(&r, "%s/\n", e->d_name);
		else if (S_ISLNK(st.st_mode))
			sb_addf(&r, "%s@\n", e->d_name);
		else
			sb_addf(&r, "%s  (%ld bytes)\n", e->d_name, (long)st.st_size);
		n++;
	}
	closedir(d);
	if (n == 0)
		sb_adds(&r, "(empty)\n");
	v = jnew_strn(r.p, r.len);
	sb_free(&r);
	return v;
}

static jv *view_file(const char *path, const jv *range, int *is_error)
{
	char err[400];
	long len, i;
	char *buf = read_file(path, &len, err, sizeof err);
	long from = 1, to = -1, line = 1;
	sb r;
	jv *v;
	const char *s;
	if (!buf) {
		*is_error = 1;
		return jnew_str(err);
	}
	if (range && range->type == J_ARR && jcount(range) == 2) {
		from = strtol(range->child->s ? range->child->s : "1", NULL, 10);
		to = strtol(range->child->next->s ? range->child->next->s : "-1", NULL, 10);
		if (from < 1)
			from = 1;
	}
	sb_init(&r);
	s = buf;
	for (i = 0; i <= len && (to < 0 || line <= to); ) {
		const char *e = memchr(s, '\n', (size_t)(len - i));
		long n = e ? e - s : len - i;
		if (!e && n == 0)
			break;
		if (line >= from)
			sb_addf(&r, "%6ld\t%.*s\n", line, (int)n, s);
		if (r.len > VIEW_CHARS) {
			sb_addf(&r, "[... cut at %d characters: view a smaller view_range ...]\n", VIEW_CHARS);
			break;
		}
		line++;
		i += n + 1;
		s += n + 1;
		if (!e)
			break;
	}
	if (len == 0)
		sb_adds(&r, "(the file is empty)\n");
	free(buf);
	v = jnew_strn(r.p ? r.p : "", r.len);
	sb_free(&r);
	return v;
}

static long count_occ(const char *hay, long hlen, const char *needle, size_t nlen, long *first)
{
	long n = 0, i;
	*first = -1;
	if (nlen == 0)
		return 0;
	for (i = 0; i + (long)nlen <= hlen; i++) {
		if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0) {
			if (n == 0)
				*first = i;
			n++;
			i += (long)nlen - 1;
		}
	}
	return n;
}

static jv *editor_do(const char *cmd, const char *path, const jv *in, int *is_error)
{
	char err[600];
	struct stat st;

	if (strcmp(cmd, "view") == 0) {
		if (stat(path, &st) < 0)
			return errf(is_error, "%s: %s", path, strerror(errno));
		return S_ISDIR(st.st_mode) ? view_dir(path, is_error) : view_file(path, jget(in, "view_range"), is_error);
	}
	if (strcmp(cmd, "create") == 0) {
		jv *t = jget(in, "file_text");
		if (!t || t->type != J_STR)
			return errf(is_error, "create needs file_text%s%s", NULL, NULL);
		if ((long)t->len > MAX_FILE)
			return errf(is_error, "file_text is larger than the editor's limit%s%s", NULL, NULL);
		if (make_parents(path) < 0)
			return errf(is_error, "can't make the folders for %s: %s", path, strerror(errno));
		if (write_file(path, t->s, t->len, err, sizeof err) < 0) {
			*is_error = 1;
			return jnew_str(err);
		}
		snprintf(err, sizeof err, "Created %s (%d lines)%s", path, count_lines(t->s, (long)t->len),
			stat(path, &st) == 0 && (st.st_mode & 0100) ? ", executable" : "");
		return jnew_str(err);
	}
	if (strcmp(cmd, "str_replace") == 0 || strcmp(cmd, "insert") == 0) {
		long len, n, first;
		char *buf = read_file(path, &len, err, sizeof err);
		sb out;
		int rc;
		if (!buf) {
			*is_error = 1;
			return jnew_str(err);
		}
		sb_init(&out);
		if (cmd[0] == 's') {
			jv *o = jget(in, "old_str"), *nw = jget(in, "new_str");
			if (!o || o->type != J_STR || o->len == 0) {
				free(buf);
				return errf(is_error, "str_replace needs a non-empty old_str%s%s", NULL, NULL);
			}
			n = count_occ(buf, len, o->s, o->len, &first);
			if (n != 1) {
				free(buf);
				if (n == 0)
					snprintf(err, sizeof err, "old_str was not found in %s", path);
				else
					snprintf(err, sizeof err, "old_str is in %s %ld times: give more context so it matches once", path, n);
				*is_error = 1;
				return jnew_str(err);
			}
			sb_add(&out, buf, (size_t)first);
			if (nw && nw->type == J_STR)
				sb_add(&out, nw->s, nw->len);
			sb_add(&out, buf + first + (long)o->len, (size_t)(len - first - (long)o->len));
		} else {
			long at = jlong(in, "insert_line", -1), line = 0, i = 0;
			jv *t = jget(in, "insert_text");
			if (!t)
				t = jget(in, "new_str");
			if (!t || t->type != J_STR || at < 0) {
				free(buf);
				return errf(is_error, "insert needs insert_line and insert_text%s%s", NULL, NULL);
			}
			while (line < at && i < len) {
				const char *e = memchr(buf + i, '\n', (size_t)(len - i));
				i = e ? e - buf + 1 : len;
				line++;
			}
			if (line < at) {
				free(buf);
				snprintf(err, sizeof err, "insert_line %ld is past the end of %s (%ld lines)", at, path, line);
				*is_error = 1;
				return jnew_str(err);
			}
			sb_add(&out, buf, (size_t)i);
			if (i > 0 && buf[i - 1] != '\n')
				sb_addc(&out, '\n');
			sb_add(&out, t->s, t->len);
			if (t->len && t->s[t->len - 1] != '\n' && i < len)
				sb_addc(&out, '\n');
			sb_add(&out, buf + i, (size_t)(len - i));
		}
		free(buf);
		if (out.failed) {
			sb_free(&out);
			return errf(is_error, "out of memory%s%s", NULL, NULL);
		}
		rc = write_file(path, out.p ? out.p : "", out.len, err, sizeof err);
		sb_free(&out);
		if (rc < 0) {
			*is_error = 1;
			return jnew_str(err);
		}
		snprintf(err, sizeof err, "Edited %s", path);
		return jnew_str(err);
	}
	return errf(is_error, "unknown command \"%s\" (this editor has view, create, str_replace and insert)%s", cmd, NULL);
}

static jv *tool_editor(const jv *in, int *is_error)
{
	const char *cmd = jstr(in, "command"), *path = jstr(in, "path");
	static char real[PATH_MAX];
	char err[400];
	int where;
	jv *v;
	if (!cmd || !path)
		return errf(is_error, "command and path are needed%s%s", NULL, NULL);
	where = path_resolve(path, real, sizeof real, err, sizeof err);
	if (where < 0) {
		*is_error = 1;
		return jnew_str(err);
	}
	if (path_is_private(real))
		return errf(is_error, "%s belongs to the CLI itself: refused%s", real, NULL);
	out_flush();
	if (where == 1) {
		int c;
		printf("!! Claude wants to %s %s, OUTSIDE the workspace\n", cmd, real);
		c = ask_user("Allow it? (y)es (n)o", "yn");
		if (c != 'y') {
			*is_error = 1;
			return jnew_str("The user declined access to this path outside the workspace.");
		}
	} else {
		const char *rel = real + strlen(cfg.ws_real) + (real[strlen(cfg.ws_real)] == '/');
		printf("[%s] %s\n", cmd, *rel ? rel : ".");
		fflush(stdout);
	}
	fs_as_sandbox(where == 0);
	v = editor_do(cmd, real, in, is_error);
	fs_as_sandbox(0);
	return v;
}

jv *tool_run(const jv *use, int *is_error)
{
	const char *name = jstr(use, "name");
	jv *in = jget(use, "input");
	*is_error = 0;
	if (!in || in->type != J_OBJ)
		return errf(is_error, "the tool input was missing or not valid JSON (was the answer cut off?)%s%s", NULL, NULL);
	if (name && strcmp(name, "bash") == 0)
		return tool_bash(in, is_error);
	if (name && strcmp(name, "str_replace_based_edit_tool") == 0)
		return tool_editor(in, is_error);
	if (name && strcmp(name, "system_command") == 0)
		return tool_system(in, is_error);
	return errf(is_error, "no tool called %s%s", name ? name : "(none)", NULL);
}
