/*
 * claude: a Claude command-line client for the DSi (docs/CLAUDE-CLI.md).
 *
 * Talks to the Claude API (Messages, streamed as server-sent events) over dsget's HTTPS client (tools/dsget/https.c, BearSSL,
 * certificates checked). Claude can write and run scripts in a workspace folder through tools that are sandboxed (sandbox.c,
 * tools.c); the user can open any workspace file in vi with /edit and run it with !.
 *
 * Licence: GPL-3.0-or-later (this repository). BearSSL is MIT.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <ctype.h>
#include <signal.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include "claude.h"
#include "https.h"

#define DEFAULT_STATE	"/var/lib/claude"
#define API_VERSION	"2026-10-21"
#define FALLBACK_BETA	"server-side-fallback-2026-07-01"
#define MAX_STEPS	40		/* tool rounds per message before asking the user */
#define BIG_REQUEST	(400L * 1024)	/* warn: the conversation is getting heavy for 16 MB */

config cfg;
volatile sig_atomic_t g_interrupted;

static hc_client cl;
static char api_key[256];
static char sessions_file[300], conv_file[300];
static jv *messages;			/* the conversation (the API's "messages") */
static jv *tools;
static char *system_prompt;
static int thinking_on = 1;
static int ascii_only = 1;
static long tot_in, tot_out, tot_cread, tot_cwrite;

/* ---- output ---------------------------------------------------------------------------------------------------------------- */

static int col;			/* the cursor's column, for word wrapping */
static char word[256];
static int wlen;
static unsigned char u8[4];
static int u8n, u8need;
static int thinking_shown;

static void raw_out(const char *s, int n)
{
	fwrite(s, 1, (size_t)n, stdout);
}

static void flush_word(void)
{
	if (!wlen)
		return;
	if (cfg.columns > 0 && col > 0 && col + wlen > cfg.columns) {
		raw_out("\n", 1);
		col = 0;
	}
	while (cfg.columns > 0 && wlen > cfg.columns) {	/* longer than a line: hard break */
		raw_out(word, cfg.columns);
		raw_out("\n", 1);
		memmove(word, word + cfg.columns, (size_t)(wlen - cfg.columns));
		wlen -= cfg.columns;
	}
	raw_out(word, wlen);
	col += wlen;
	wlen = 0;
}

static void put_ch(char c)
{
	if (thinking_shown) {	/* clear "thinking..." */
		raw_out("\r            \r", 14);
		thinking_shown = 0;
		col = 0;
	}
	if (c == '\n') {
		flush_word();
		raw_out("\n", 1);
		col = 0;
	} else if (c == ' ' || c == '\t') {
		flush_word();
		if (cfg.columns > 0 && col >= cfg.columns) {
			raw_out("\n", 1);
			col = 0;
		} else if (col > 0) {
			raw_out(" ", 1);
			col++;
		}
	} else {
		if (wlen >= (int)sizeof word)
			flush_word();
		word[wlen++] = c;
		if (cfg.columns <= 0)
			flush_word();
	}
}

/* the console font is ASCII: typographic characters become their plain look-alikes */
static void put_codepoint(unsigned c)
{
	const char *r = NULL;
	if (c < 0x80) {
		put_ch((char)c);
		return;
	}
	if (!ascii_only) {
		int i;
		for (i = 0; i < u8n; i++)
			put_ch((char)u8[i]);
		return;
	}
	switch (c) {
	case 0x2018: case 0x2019: case 0x2032: r = "'"; break;
	case 0x201c: case 0x201d: case 0x2033: r = "\""; break;
	case 0x2013: case 0x2212: r = "-"; break;
	case 0x2014: r = "--"; break;
	case 0x2026: r = "..."; break;
	case 0x2022: case 0x00b7: r = "*"; break;
	case 0x00a0: case 0x2009: case 0x202f: r = " "; break;
	case 0x2192: r = "->"; break;
	case 0x2190: r = "<-"; break;
	case 0x00d7: r = "x"; break;
	case 0x2264: r = "<="; break;
	case 0x2265: r = ">="; break;
	case 0x2713: case 0x2714: r = "v"; break;
	case 0x00b0: r = " deg"; break;
	default: r = "?"; break;
	}
	while (*r)
		put_ch(*r++);
}

void out_text(const char *s, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (u8need) {
			if ((c & 0xc0) == 0x80) {
				u8[u8n++] = c;
				if (u8n == u8need) {
					unsigned cp;
					if (u8need == 2)
						cp = ((u8[0] & 0x1fu) << 6) | (u8[1] & 0x3fu);
					else if (u8need == 3)
						cp = ((u8[0] & 0x0fu) << 12) | ((u8[1] & 0x3fu) << 6) | (u8[2] & 0x3fu);
					else
						cp = ((u8[0] & 0x07u) << 18) | ((u8[1] & 0x3fu) << 12) | ((u8[2] & 0x3fu) << 6) | (u8[3] & 0x3fu);
					put_codepoint(cp);
					u8need = 0;
				}
				continue;
			}
			u8need = 0;
			put_codepoint(0xfffd);
		}
		if (c < 0x80) {
			if (c >= 0x20 || c == '\n' || c == '\t')
				put_ch((char)c);
		} else if ((c & 0xe0) == 0xc0 || (c & 0xf0) == 0xe0 || (c & 0xf8) == 0xf0) {
			u8[0] = c;
			u8n = 1;
			u8need = (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : 4;
		} else {
			put_codepoint(0xfffd);
		}
	}
	fflush(stdout);
}

void out_flush(void)
{
	flush_word();
	if (thinking_shown) {
		raw_out("\r            \r", 14);
		thinking_shown = 0;
		col = 0;
	}
	if (col > 0) {
		raw_out("\n", 1);
		col = 0;
	}
	fflush(stdout);
}

void say(const char *fmt, ...)
{
	va_list ap;
	out_flush();
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

/* ---- input ----------------------------------------------------------------------------------------------------------------- */

/* one line from the keyboard (without the newline); -1 at the end of input, -2 when Ctrl-C cut it short */
static int read_line(char *buf, size_t max)
{
	size_t n;
	clearerr(stdin);
	if (!fgets(buf, (int)max, stdin)) {
		if (g_interrupted) {
			g_interrupted = 0;
			putchar('\n');
			return -2;
		}
		return -1;
	}
	n = strlen(buf);
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = 0;
	return (int)n;
}

int ask_user(const char *question, const char *choices)
{
	char line[64];
	int tries;
	out_flush();
	for (tries = 0; tries < 3; tries++) {
		int n;
		printf("%s: ", question);
		fflush(stdout);
		n = read_line(line, sizeof line);
		if (n < 0)
			return 0;
		if (n > 0 && strchr(choices, tolower((unsigned char)line[0])))
			return tolower((unsigned char)line[0]);
	}
	return 0;
}

/* ---- the user's voice (later) ------------------------------------------------------------------------------------------------
 * Dictation will plug in here: record from /dev/dsp while a button is held, send the audio to a cloud speech-to-text service
 * over the same HTTPS client, and put the text into the input line for the user to edit before sending (docs/CLAUDE-CLI.md,
 * "Voice input, later"). The Claude API itself takes no audio. */
static int voice_input(char *buf, size_t max)
{
	(void)buf;
	(void)max;
	say("Voice input is not built yet (docs/CLAUDE-CLI.md, \"Voice input, later\").");
	return -1;
}

/* ---- configuration ------------------------------------------------------------------------------------------------------- */

static void set_defaults(void)
{
	memset(&cfg, 0, sizeof cfg);
	snprintf(cfg.model, sizeof cfg.model, "claude-opus-5-5");
	snprintf(cfg.effort, sizeof cfg.effort, "medium");
	cfg.max_tokens = 64000;
	snprintf(cfg.api_url, sizeof cfg.api_url, "https://api.anthropic.com/v1/messages");
	cfg.fallbacks = 1;
	snprintf(cfg.roots, sizeof cfg.roots, "/usr/share/dsget/roots.pem");
	snprintf(cfg.state_dir, sizeof cfg.state_dir, "%s", DEFAULT_STATE);
	snprintf(cfg.key_file, sizeof cfg.key_file, "%s/api-key", DEFAULT_STATE);
	snprintf(cfg.workspace, sizeof cfg.workspace, "/home/claude");
	cfg.uid = cfg.gid = 2000;
	cfg.cmd_timeout = 120;
	cfg.fsize_kb = 4096;
	cfg.nproc = 16;
	snprintf(cfg.shell, sizeof cfg.shell, "/bin/hush");
	cfg.columns = -1;
	cfg.lockdown = 1;
}

static void set_option(const char *k, const char *v, const char *where, int line)
{
#define STR(name, field) if (strcmp(k, name) == 0) { snprintf(cfg.field, sizeof cfg.field, "%s", v); return; }
#define NUM(name, field) if (strcmp(k, name) == 0) { cfg.field = atol(v); return; }
	STR("model", model)
	STR("effort", effort)
	NUM("max_tokens", max_tokens)
	STR("api_url", api_url)
	NUM("fallbacks", fallbacks)
	STR("roots", roots)
	STR("key_file", key_file)
	STR("workspace", workspace)
	NUM("sandbox_uid", uid)
	NUM("sandbox_gid", gid)
	NUM("command_timeout", cmd_timeout)
	NUM("max_file_kb", fsize_kb)
	NUM("max_processes", nproc)
	NUM("auto_approve", approve_auto)
	STR("shell", shell)
	STR("editor", editor)
	NUM("columns", columns)
	NUM("lockdown", lockdown)
	STR("lockdown_root", lockdown_root)
	if (strcmp(k, "thinking") == 0) { thinking_on = atoi(v); return; }
	if (strcmp(k, "ascii") == 0) { ascii_only = atoi(v); return; }
	fprintf(stderr, "claude: %s line %d: unknown setting \"%s\"\n", where, line, k);
#undef STR
#undef NUM
}

static void load_config(const char *file)
{
	FILE *f = fopen(file, "r");
	char line[512];
	int n = 0;
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		char *k = line, *v, *e;
		n++;
		while (isspace((unsigned char)*k))
			k++;
		if (!*k || *k == '#')
			continue;
		v = strchr(k, '=');
		if (!v)
			continue;
		*v++ = 0;
		for (e = v - 2; e >= k && isspace((unsigned char)*e); e--)
			*e = 0;
		while (isspace((unsigned char)*v))
			v++;
		for (e = v + strlen(v) - 1; e >= v && isspace((unsigned char)*e); e--)
			*e = 0;
		set_option(k, v, file, n);
	}
	fclose(f);
}

static int load_key(void)
{
	const char *e = getenv("ANTHROPIC_API_KEY");
	FILE *f;
	char *p;
	if (e && *e) {
		snprintf(api_key, sizeof api_key, "%s", e);
		return 0;
	}
	f = fopen(cfg.key_file, "r");
	if (!f)
		return -1;
	if (!fgets(api_key, sizeof api_key, f))
		api_key[0] = 0;
	fclose(f);
	for (p = api_key; *p && !isspace((unsigned char)*p); p++)
		;
	*p = 0;
	return api_key[0] ? 0 : -1;
}

static void detect_screen(void)
{
	struct winsize w;
	if (cfg.columns >= 0)
		return;
	if (ioctl(1, TIOCGWINSZ, &w) == 0 && w.ws_col > 0)
		cfg.columns = w.ws_col;
	else if (getenv("COLUMNS"))
		cfg.columns = atoi(getenv("COLUMNS"));
	else
		cfg.columns = 0;
}

static void detect_tools(void)
{
	if (access(cfg.shell, X_OK) != 0)
		snprintf(cfg.shell, sizeof cfg.shell, "/bin/sh");
	if (!cfg.editor[0]) {
		if (access("/usr/local/bin/busybox-modern", X_OK) == 0)
			snprintf(cfg.editor, sizeof cfg.editor, "busybox-modern vi");
		else
			snprintf(cfg.editor, sizeof cfg.editor, "vi");
	}
}

static void make_system_prompt(void)
{
	sb s;
	sb_init(&s);
	sb_addf(&s,
		"You are Claude, running as a command-line assistant on a Nintendo DSi handheld. It runs dsix Linux: uClinux 2.6.14 on "
		"an ARM946E-S at 134 MHz with 16 MB of RAM, no MMU and no FPU. The user types on the DSi's small keyboard and reads "
		"a text screen about %d columns wide, so keep answers short and plain: no Markdown headings, tables or bold, short "
		"lines, and code only when it is needed.\n\n"
		"Your workspace is %s. The bash tool runs each command in a fresh BusyBox hush shell (not bash) as an unprivileged "
		"user, with the workspace as the working directory. Only the workspace and /tmp are writable; the rest of the system "
		"is read-only to you, and a command is stopped after %d seconds. The programs available are BusyBox applets "
		"(ls, cat, grep, sed, awk, head, tail, sort, wc, find, tr, cut, date, wget...) and the system's own tools; there is "
		"no python, perl, bash or compiler. There is no fork(): avoid long pipelines and heavy loops, the CPU is slow and "
		"memory is tight. /tmp is in RAM.\n\n"
		"Use the str_replace_based_edit_tool to read and write files, with paths inside %s. A new file that starts with #! "
		"is made executable. Write scripts for hush: start them with #!/bin/hush, avoid bash-only syntax and the \"local\" "
		"keyword, and run them as ./name. The user can open any workspace file in vi with /edit NAME and run commands with !.\n\n"
		"The system_command tool runs a command as root outside the sandbox, and the user must approve each one: use it only "
		"when the task really needs it (installing packages with dspkg, reading system logs), and say why. Never try to "
		"reach the CLI's own settings or its API key.",
		cfg.columns > 0 ? cfg.columns : 42, cfg.ws_real, cfg.cmd_timeout, cfg.ws_real);
	system_prompt = sb_take(&s);
}

/* ---- the conversation ------------------------------------------------------------------------------------------------------ */

static void save_conversation(void)
{
	sb b;
	char tmp[320];
	int fd;
	if (!conv_file[0])
		return;
	sb_init(&b);
	json_write(&b, messages);
	snprintf(tmp, sizeof tmp, "%s.tmp", conv_file);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd >= 0) {
		if (write(fd, b.p, b.len) == (ssize_t)b.len && fsync(fd) == 0 && close(fd) == 0)
			rename(tmp, conv_file);
		else
			unlink(tmp);
	}
	sb_free(&b);
}

static int load_conversation(void)
{
	int fd = open(conv_file, O_RDONLY);
	struct stat st;
	char *buf;
	const char *err = NULL;
	jv *v;
	if (fd < 0 || fstat(fd, &st) < 0) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	buf = malloc((size_t)st.st_size + 1);
	if (!buf || read(fd, buf, (size_t)st.st_size) != (ssize_t)st.st_size) {
		free(buf);
		close(fd);
		return -1;
	}
	close(fd);
	v = json_parse(buf, (size_t)st.st_size, &err);
	free(buf);
	if (!v || v->type != J_ARR) {
		json_free(v);
		say("The saved conversation could not be read (%s): starting a new one.", err ? err : "not a list");
		return -1;
	}
	json_free(messages);
	messages = v;
	return 0;
}

static jv *last_message(void)
{
	return messages->last;
}

/* the user's text: a new message, or added to the last one when that is already the user's (tool results) */
static void add_user_text(const char *text)
{
	jv *m = last_message(), *content, *b;
	const char *role = m ? jstr(m, "role") : NULL;
	if (role && strcmp(role, "user") == 0) {
		content = jget(m, "content");
		if (content && content->type == J_STR) {	/* make it a list of blocks */
			jv *t = jnew(J_OBJ);
			jadd(t, "type", jnew_str("text"));
			jadd(t, "text", jnew_strn(content->s, content->len));
			jset(m, "content", jnew(J_ARR));
			content = jget(m, "content");
			jpush(content, t);
		}
	} else {
		m = jpush(messages, jnew(J_OBJ));
		jadd(m, "role", jnew_str("user"));
		content = jadd(m, "content", jnew(J_ARR));
	}
	b = jpush(content, jnew(J_OBJ));
	jadd(b, "type", jnew_str("text"));
	jadd(b, "text", jnew_str(text));
}

/* drop messages until only N are left */
static void truncate_messages(int n)
{
	while (jcount(messages) > n)
		jremove(messages, messages->last);
}

/* ---- one API call, streamed ----------------------------------------------------------------------------------------------- */

#define MAXB 64

typedef struct {
	jv *block[MAXB];
	sb acc[MAXB];
	sb sig[MAXB];
	int bad[MAXB];		/* a tool_use whose input was not valid JSON */
	int nb;
	char stop_reason[32];
	char refusal_cat[64];
	char model[64];
	char error[400];
	int got_content;
} stream_state;

static void st_free(stream_state *st)
{
	int i;
	for (i = 0; i < MAXB; i++) {
		json_free(st->block[i]);
		sb_free(&st->acc[i]);
		sb_free(&st->sig[i]);
	}
	memset(st, 0, sizeof *st);
}

static void on_event(stream_state *st, const jv *ev)
{
	const char *type = jstr(ev, "type");
	long idx = jlong(ev, "index", -1);
	if (!type)
		return;
	if (strcmp(type, "message_start") == 0) {
		jv *m = jget(ev, "message"), *u = jget(m, "usage");
		if (jstr(m, "model"))
			snprintf(st->model, sizeof st->model, "%s", jstr(m, "model"));
		tot_in += jlong(u, "input_tokens", 0);
		tot_cread += jlong(u, "cache_read_input_tokens", 0);
		tot_cwrite += jlong(u, "cache_creation_input_tokens", 0);
	} else if (strcmp(type, "content_block_start") == 0) {
		jv *b = jget(ev, "content_block");
		const char *bt = jstr(b, "type");
		if (idx < 0 || idx >= MAXB || !b)
			return;
		json_free(st->block[idx]);
		st->block[idx] = json_clone(b);
		sb_reset(&st->acc[idx]);
		sb_reset(&st->sig[idx]);
		if (idx + 1 > st->nb)
			st->nb = (int)idx + 1;
		st->got_content = 1;
		if (bt && strcmp(bt, "text") == 0 && jstr(b, "text")) {
			sb_adds(&st->acc[idx], jstr(b, "text"));
			out_text(jstr(b, "text"), strlen(jstr(b, "text")));
		} else if (bt && strcmp(bt, "thinking") == 0) {
			if (jstr(b, "thinking"))
				sb_adds(&st->acc[idx], jstr(b, "thinking"));
			if (jstr(b, "signature"))
				sb_adds(&st->sig[idx], jstr(b, "signature"));
			if (col == 0 && !thinking_shown) {
				raw_out("thinking...", 11);
				fflush(stdout);
				thinking_shown = 1;
			}
		} else if (bt && strcmp(bt, "fallback") == 0) {
			const char *from = jstr(jget(b, "from"), "model"), *to = jstr(jget(b, "to"), "model");
			say("[%s declined; %s continues]", from ? from : "the model", to ? to : "another model");
		}
	} else if (strcmp(type, "content_block_delta") == 0) {
		jv *d = jget(ev, "delta");
		const char *dt = jstr(d, "type");
		jv *x;
		if (idx < 0 || idx >= MAXB || !dt)
			return;
		if (strcmp(dt, "text_delta") == 0 && (x = jget(d, "text")) && x->type == J_STR) {
			sb_add(&st->acc[idx], x->s, x->len);
			out_text(x->s, x->len);
		} else if (strcmp(dt, "thinking_delta") == 0 && (x = jget(d, "thinking")) && x->type == J_STR) {
			sb_add(&st->acc[idx], x->s, x->len);
		} else if (strcmp(dt, "signature_delta") == 0 && (x = jget(d, "signature")) && x->type == J_STR) {
			sb_add(&st->sig[idx], x->s, x->len);
		} else if (strcmp(dt, "input_json_delta") == 0 && (x = jget(d, "partial_json")) && x->type == J_STR) {
			sb_add(&st->acc[idx], x->s, x->len);
		}
	} else if (strcmp(type, "content_block_stop") == 0) {
		jv *b;
		const char *bt;
		if (idx < 0 || idx >= MAXB || !(b = st->block[idx]))
			return;
		bt = jstr(b, "type");
		if (!bt)
			return;
		if (strcmp(bt, "text") == 0) {
			jset(b, "text", jnew_strn(st->acc[idx].p ? st->acc[idx].p : "", st->acc[idx].len));
		} else if (strcmp(bt, "thinking") == 0) {
			jset(b, "thinking", jnew_strn(st->acc[idx].p ? st->acc[idx].p : "", st->acc[idx].len));
			if (st->sig[idx].len)
				jset(b, "signature", jnew_strn(st->sig[idx].p, st->sig[idx].len));
		} else if (strcmp(bt, "tool_use") == 0) {
			const char *err = NULL;
			jv *in = st->acc[idx].len ? json_parse(st->acc[idx].p, st->acc[idx].len, &err) : jnew(J_OBJ);
			if (!in || in->type != J_OBJ) {
				json_free(in);
				in = jnew(J_OBJ);
				st->bad[idx] = 1;
			}
			jset(b, "input", in);
		}
		sb_free(&st->acc[idx]);
		sb_free(&st->sig[idx]);
	} else if (strcmp(type, "message_delta") == 0) {
		jv *d = jget(ev, "delta"), *u = jget(ev, "usage");
		if (jstr(d, "stop_reason"))
			snprintf(st->stop_reason, sizeof st->stop_reason, "%s", jstr(d, "stop_reason"));
		if (jstr(jget(d, "stop_details"), "category"))
			snprintf(st->refusal_cat, sizeof st->refusal_cat, "%s", jstr(jget(d, "stop_details"), "category"));
		tot_out += jlong(u, "output_tokens", 0);
	} else if (strcmp(type, "error") == 0) {
		jv *e = jget(ev, "error");
		snprintf(st->error, sizeof st->error, "%s: %s", jstr(e, "type") ? jstr(e, "type") : "error",
			jstr(e, "message") ? jstr(e, "message") : "(no message)");
	}
}

static char *build_request(void)
{
	jv *req = jnew(J_OBJ), *sys, *t, *x;
	sb b;
	jadd(req, "model", jnew_str(cfg.model));
	jadd(req, "max_tokens", jnew_num(cfg.max_tokens));
	jadd(req, "stream", jnew_bool(1));
	sys = jadd(req, "system", jnew(J_ARR));
	t = jpush(sys, jnew(J_OBJ));
	jadd(t, "type", jnew_str("text"));
	jadd(t, "text", jnew_str(system_prompt));
	/* the tools and the messages are borrowed: linked in for writing, unlinked after */
	if (thinking_on) {
		x = jadd(req, "thinking", jnew(J_OBJ));
		jadd(x, "type", jnew_str("adaptive"));
	}
	if (cfg.effort[0]) {
		x = jadd(req, "output_config", jnew(J_OBJ));
		jadd(x, "effort", jnew_str(cfg.effort));
	}
	x = jadd(req, "cache_control", jnew(J_OBJ));
	jadd(x, "type", jnew_str("ephemeral"));
	if (cfg.fallbacks)
		jadd(req, "fallbacks", jnew_str("default"));
	sb_init(&b);
	json_write(&b, req);
	/* add "tools" and "messages" by hand, so the big conversation is not copied */
	b.len--;	/* the closing brace */
	sb_adds(&b, ",\"tools\":");
	json_write(&b, tools);
	sb_adds(&b, ",\"messages\":");
	json_write(&b, messages);
	sb_addc(&b, '}');
	json_free(req);
	if (b.failed) {
		sb_free(&b);
		return NULL;
	}
	return sb_take(&b);
}

static int retryable(int status)
{
	return status == 408 || status == 429 || status == 500 || status == 502 || status == 503 || status == 504 || status == 529;
}

/* one request; on success the assistant's message (owned by the caller), else NULL with *fatal set when retrying won't help */
static jv *api_call(stream_state *st, int *fatal, int *status_out)
{
	char *body = build_request();
	char headers[600];
	hc_resp r;
	sb line;
	char buf[1024];
	long n;
	jv *msg = NULL, *content;
	int i;

	*fatal = 0;
	*status_out = 0;
	if (!body) {
		*fatal = 1;
		say("Out of memory building the request: /clear starts a new conversation.");
		return NULL;
	}
	if (strlen(body) > BIG_REQUEST)
		say("(the conversation is %ld KB: /clear starts a new one and frees memory)", (long)(strlen(body) / 1024));
	snprintf(headers, sizeof headers,
		"x-api-key: %s\r\nanthropic-version: " API_VERSION "\r\ncontent-type: application/json\r\naccept: text/event-stream\r\n%s",
		api_key, cfg.fallbacks ? "anthropic-beta: " FALLBACK_BETA "\r\n" : "");
	if (hc_request(&cl, "POST", cfg.api_url, headers, body, strlen(body), 0, &r) < 0) {
		free(body);
		snprintf(st->error, sizeof st->error, "%s", g_interrupted ? "interrupted" : cl.err);
		return NULL;
	}
	free(body);
	*status_out = r.status;
	if (r.status != 200) {	/* an error: the body is JSON */
		sb eb;
		const char *err = NULL;
		jv *e;
		sb_init(&eb);
		while ((n = hc_read(&r, buf, sizeof buf)) > 0 && eb.len < 8192)
			sb_add(&eb, buf, (size_t)n);
		hc_end(&r);
		e = eb.len ? json_parse(eb.p, eb.len, &err) : NULL;
		snprintf(st->error, sizeof st->error, "HTTP %d: %s", r.status,
			jstr(jget(e, "error"), "message") ? jstr(jget(e, "error"), "message") : (eb.p ? eb.p : ""));
		json_free(e);
		sb_free(&eb);
		*fatal = !retryable(r.status);
		return NULL;
	}
	sb_init(&line);
	while ((n = hc_read(&r, buf, sizeof buf)) > 0) {
		long i0 = 0, k;
		for (k = 0; k < n; k++) {
			if (buf[k] != '\n')
				continue;
			sb_add(&line, buf + i0, (size_t)(k - i0));
			i0 = k + 1;
			if (line.len && line.p[line.len - 1] == '\r')
				line.p[--line.len] = 0;
			if (line.len > 6 && strncmp(line.p, "data: ", 6) == 0) {
				const char *err = NULL;
				jv *ev = json_parse(line.p + 6, line.len - 6, &err);
				if (ev)
					on_event(st, ev);
				json_free(ev);
			}
			sb_reset(&line);
		}
		sb_add(&line, buf + i0, (size_t)(n - i0));
		if (g_interrupted)
			break;
	}
	sb_free(&line);
	if (n < 0 || g_interrupted) {
		hc_end(&r);
		if (!st->error[0])
			snprintf(st->error, sizeof st->error, "%s", g_interrupted ? "interrupted" : cl.err);
		return NULL;
	}
	hc_end(&r);
	if (st->error[0])
		return NULL;
	if (!st->stop_reason[0]) {
		snprintf(st->error, sizeof st->error, "the answer ended early (no stop reason)");
		return NULL;
	}
	msg = jnew(J_OBJ);
	jadd(msg, "role", jnew_str("assistant"));
	content = jadd(msg, "content", jnew(J_ARR));
	for (i = 0; i < st->nb; i++) {
		if (st->block[i]) {
			jv *b = st->block[i];
			st->block[i] = NULL;
			if (st->bad[i]) {	/* remember for tool_run: an input that could not be read */
				jv *in = jget(b, "input");
				if (in)
					jadd(in, "__bad", jnew_bool(1));
			}
			jpush(content, b);
		}
	}
	/* after a refusal fallback, the declined model's thinking and tool calls before the last boundary are not echoed */
	{
		jv *b, *lastfb = NULL;
		for (b = content->child; b; b = b->next)
			if (jstr(b, "type") && strcmp(jstr(b, "type"), "fallback") == 0)
				lastfb = b;
		if (lastfb) {
			jv *nx;
			for (b = content->child; b && b != lastfb; b = nx) {
				const char *t = jstr(b, "type");
				nx = b->next;
				if (t && (strcmp(t, "thinking") == 0 || strcmp(t, "redacted_thinking") == 0 || strcmp(t, "tool_use") == 0
						|| strcmp(t, "server_tool_use") == 0))
					jremove(content, b);
			}
		}
	}
	return msg;
}

/* tool calls in a message, run in order; the results as one user message (NULL when there were none) */
static jv *run_tools(jv *msg)
{
	jv *content = jget(msg, "content"), *b, *res = NULL, *rc = NULL;
	for (b = content ? content->child : NULL; b; b = b->next) {
		const char *t = jstr(b, "type");
		jv *r, *out, *in;
		int is_error = 0;
		if (!t || strcmp(t, "tool_use") != 0)
			continue;
		if (!res) {
			out_flush();
			res = jnew(J_OBJ);
			jadd(res, "role", jnew_str("user"));
			rc = jadd(res, "content", jnew(J_ARR));
		}
		in = jget(b, "input");
		if (jget(in, "__bad")) {
			jremove(in, jget(in, "__bad"));
			is_error = 1;
			out = jnew_str("The tool input was cut off or was not valid JSON, so nothing ran. Try again, smaller.");
		} else if (g_interrupted) {
			is_error = 1;
			out = jnew_str("Not run: the user pressed Ctrl-C.");
		} else {
			out = tool_run(b, &is_error);
		}
		r = jpush(rc, jnew(J_OBJ));
		jadd(r, "type", jnew_str("tool_result"));
		jadd(r, "tool_use_id", jnew_str(jstr(b, "id") ? jstr(b, "id") : ""));
		jadd(r, "content", out);
		if (is_error)
			jadd(r, "is_error", jnew_bool(1));
	}
	return res;
}

/*
 * Sends the conversation and follows Claude's tool calls until it answers. Returns 0, or -1 when it stopped on an error
 * (the conversation then ends with a user message: /retry sends it again).
 */
static int converse(int keep_on_refusal_from)
{
	int steps = 0;
	for (;;) {
		stream_state st;
		jv *msg, *res;
		int fatal, status, attempt;

		memset(&st, 0, sizeof st);
		for (attempt = 0;; attempt++) {
			g_interrupted = 0;
			msg = api_call(&st, &fatal, &status);
			if (msg || fatal || g_interrupted || st.got_content || attempt >= 3)
				break;
			out_flush();
			say("(%s; trying again in %d s)", st.error, attempt == 0 ? 2 : attempt == 1 ? 5 : 15);
			sleep(attempt == 0 ? 2 : attempt == 1 ? 5 : 15);
			st_free(&st);
		}
		out_flush();
		if (!msg) {
			if (g_interrupted)
				say("Interrupted. /retry sends your message again.");
			else
				say("Error: %s\n/retry sends your message again.", st.error);
			if (status == 400 && strstr(st.error, "fallback"))
				say("(If the model does not take refusal fallbacks, put fallbacks=0 in %s/config.)", cfg.state_dir);
			st_free(&st);
			g_interrupted = 0;
			return -1;
		}
		if (st.model[0] && strcmp(st.model, cfg.model) != 0 && cfg.verbose)
			say("(answered by %s)", st.model);
		if (strcmp(st.stop_reason, "refusal") == 0) {
			say("[Claude declined this request%s%s%s. Your message was taken back.]", st.refusal_cat[0] ? " (" : "",
				st.refusal_cat, st.refusal_cat[0] ? ")" : "");
			json_free(msg);
			st_free(&st);
			truncate_messages(keep_on_refusal_from);
			save_conversation();
			return 0;
		}
		jpush(messages, msg);
		if (strcmp(st.stop_reason, "max_tokens") == 0)
			say("[the answer was cut off: max_tokens %ld]", cfg.max_tokens);
		st_free(&st);
		res = run_tools(msg);
		if (!res) {
			save_conversation();
			return 0;
		}
		jpush(messages, res);
		save_conversation();
		if (g_interrupted) {
			g_interrupted = 0;
			say("Stopped. Type a message to go on (or /retry to let Claude continue).");
			return 0;
		}
		if (++steps % MAX_STEPS == 0 && ask_user("Claude has made many tool calls. Keep going? (y)es (n)o", "yn") != 'y') {
			say("Paused. /retry lets Claude continue.");
			return 0;
		}
	}
}

/* ---- commands --------------------------------------------------------------------------------------------------------------- */

static void price(const char *model, double *in, double *out)
{
	/* US dollars per million tokens (docs/CLAUDE-CLI.md; check the current price list) */
	if (strstr(model, "haiku-5-5")) { *in = 0.10; *out = 0.50; }
	else if (strstr(model, "sonnet")) { *in = 2; *out = 10; }
	else if (strstr(model, "opus-5-5")) { *in = 4; *out = 20; }
	else if (strstr(model, "fable-5-2")) { *in = 8; *out = 40; }
	else { *in = 5; *out = 25; }
}

static void show_cost(void)
{
	/* integer cents and hundredths: no FPU, so keep the arithmetic simple */
	double pin, pout;
	long mc;
	price(cfg.model, &pin, &pout);
	mc = (long)((tot_in * pin + tot_cwrite * pin * 1.25 + tot_cread * pin * 0.1 + tot_out * pout) / 10000.0);	/* 1/100 cent */
	say("This session: %ld input tokens (+%ld cache write, %ld cache read), %ld output tokens.", tot_in, tot_cwrite, tot_cread,
		tot_out);
	say("About US$%ld.%04ld at %s list prices.", mc / 10000, mc % 10000, cfg.model);
}

static void help(void)
{
	say("Type a message and press Enter (end a line with \\ to go on to the next one).\n"
		"/edit FILE   open a workspace file in vi\n"
		"!COMMAND     run a command in the workspace (sandboxed)\n"
		"/ls          the workspace's files\n"
		"/retry       send the last message again\n"
		"/clear       start a new conversation\n"
		"/model NAME  /effort LEVEL  change the model or effort\n"
		"/auto on|off run Claude's sandboxed commands without asking\n"
		"/cost        tokens used\n"
		"/quit        leave (the conversation is kept: claude -c)");
}

static void cmd_edit(const char *arg)
{
	char real[1024], err[300], ed[160], *argv[8], *tok;
	int argc = 0, where;
	while (*arg == ' ')
		arg++;
	if (!*arg) {
		say("usage: /edit FILE (in %s)", cfg.ws_real);
		return;
	}
	where = path_resolve(arg, real, sizeof real, err, sizeof err);
	if (where < 0) {
		say("%s", err);
		return;
	}
	if (where != 0) {
		say("/edit opens files in the workspace (%s) only.", cfg.ws_real);
		return;
	}
	snprintf(ed, sizeof ed, "%s", cfg.editor);
	for (tok = strtok(ed, " "); tok && argc < 6; tok = strtok(NULL, " "))
		argv[argc++] = tok;
	argv[argc++] = real;
	argv[argc] = NULL;
	run_interactive(argv, 1);
}

static void cmd_shell(const char *cmd)
{
	char *argv[4];
	int rc;
	argv[0] = cfg.shell;
	argv[1] = "-c";
	argv[2] = (char *)cmd;
	argv[3] = NULL;
	rc = run_interactive(argv, 1);
	if (rc != 0)
		say("[exit code %d]", rc);
}

static void new_conversation(void)
{
	json_free(messages);
	messages = jnew(J_ARR);
	save_conversation();
}

/* returns 1 to quit */
static int command(const char *line, int *send_retry)
{
	char cmd[32];
	const char *arg;
	size_t n = strcspn(line + 1, " ");
	*send_retry = 0;
	if (line[0] == '!') {
		cmd_shell(line + 1);
		return 0;
	}
	snprintf(cmd, sizeof cmd, "%.*s", (int)(n < sizeof cmd - 1 ? n : sizeof cmd - 1), line + 1);
	arg = line + 1 + n;
	while (*arg == ' ')
		arg++;
	if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0 || strcmp(cmd, "q") == 0)
		return 1;
	if (strcmp(cmd, "help") == 0 || strcmp(cmd, "h") == 0 || strcmp(cmd, "?") == 0)
		help();
	else if (strcmp(cmd, "edit") == 0 || strcmp(cmd, "vi") == 0)
		cmd_edit(arg);
	else if (strcmp(cmd, "run") == 0)
		cmd_shell(arg);
	else if (strcmp(cmd, "ls") == 0)
		cmd_shell("ls -l");
	else if (strcmp(cmd, "clear") == 0 || strcmp(cmd, "new") == 0) {
		new_conversation();
		say("New conversation.");
	} else if (strcmp(cmd, "retry") == 0 || strcmp(cmd, "continue") == 0) {
		jv *m = last_message();
		if (m && jstr(m, "role") && strcmp(jstr(m, "role"), "user") == 0)
			*send_retry = 1;
		else
			say("Nothing to send: the last message is Claude's.");
	} else if (strcmp(cmd, "model") == 0) {
		if (*arg)
			snprintf(cfg.model, sizeof cfg.model, "%s", arg);
		say("model: %s", cfg.model);
	} else if (strcmp(cmd, "effort") == 0) {
		if (*arg)
			snprintf(cfg.effort, sizeof cfg.effort, "%s", arg);
		say("effort: %s", cfg.effort[0] ? cfg.effort : "(the model's default)");
	} else if (strcmp(cmd, "auto") == 0) {
		if (strcmp(arg, "on") == 0)
			cfg.approve_auto = 1;
		else if (strcmp(arg, "off") == 0)
			cfg.approve_auto = 0;
		say("Claude's sandboxed commands: %s", cfg.approve_auto ? "run without asking" : "asked first");
	} else if (strcmp(cmd, "cost") == 0) {
		show_cost();
	} else if (strcmp(cmd, "voice") == 0) {
		char b[8];
		voice_input(b, sizeof b);
	} else {
		say("Unknown command /%s: /help lists them.", cmd);
	}
	return 0;
}

/* ---- main ------------------------------------------------------------------------------------------------------------------ */

static void on_sigint(int s)
{
	(void)s;
	g_interrupted = 1;
}

static void usage(void)
{
	fputs("claude " CLAUDE_VERSION ": Claude on the DSi (docs/CLAUDE-CLI.md)\n"
		"usage: claude [-c] [-y] [-m MODEL] [-p MESSAGE]\n"
		"  -c          continue the last conversation\n"
		"  -p MESSAGE  send one message, print the answer, and leave\n"
		"  -m MODEL    the model (default claude-opus-5-5, or model= in the config)\n"
		"  -y          run Claude's sandboxed commands without asking (system commands are always asked)\n"
		"  -v          show connections and timings\n"
		"  --check     test the sandbox: what can Claude's commands change?\n"
		"  --lockdown  close every file outside the workspace to Claude's commands (done once by itself)\n"
		"Settings: " DEFAULT_STATE "/config (key=value lines); the API key: " DEFAULT_STATE "/api-key\n", stderr);
}

static void set_proxy(char *hostbuf, size_t max)
{
	const char *p = getenv("https_proxy");
	char *c;
	if (!p || !*p)
		p = getenv("HTTPS_PROXY");
	if (!p || !*p || strncmp(cfg.api_url, "https://", 8) != 0)
		return;
	if (strncmp(p, "http://", 7) == 0)
		p += 7;
	if (strchr(p, '@'))
		p = strchr(p, '@') + 1;
	snprintf(hostbuf, max, "%s", p);
	hostbuf[strcspn(hostbuf, "/")] = 0;
	c = strrchr(hostbuf, ':');
	cl.proxy_port = 3128;
	if (c) {
		*c = 0;
		cl.proxy_port = (unsigned)atoi(c + 1);
	}
	cl.proxy_host = hostbuf;
}

int main(int argc, char **argv)
{
	static char proxy[256];
	const char *once = NULL, *model = NULL, *conf;
	char line[4096], err[400];
	int cont = 0, check = 0, lockdown = 0, i, yes = 0, verbose = 0;
	struct sigaction sa;
	int have_conv;

	set_defaults();
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-c") == 0)
			cont = 1;
		else if (strcmp(argv[i], "-y") == 0)
			yes = 1;
		else if (strcmp(argv[i], "-v") == 0)
			verbose++;
		else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc)
			once = argv[++i];
		else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc)
			model = argv[++i];
		else if (strcmp(argv[i], "--check") == 0)
			check = 1;
		else if (strcmp(argv[i], "--lockdown") == 0)
			lockdown = 1;
		else if (strcmp(argv[i], "--version") == 0) {
			puts("claude " CLAUDE_VERSION);
			return 0;
		} else {
			usage();
			return 2;
		}
	}
	conf = getenv("CLAUDE_CONFIG");
	if (conf && *conf) {
		load_config(conf);
	} else {
		snprintf(line, sizeof line, "%s/config", cfg.state_dir);
		load_config(line);
	}
	if (getenv("CLAUDE_API_URL"))
		snprintf(cfg.api_url, sizeof cfg.api_url, "%s", getenv("CLAUDE_API_URL"));
	if (model)
		snprintf(cfg.model, sizeof cfg.model, "%s", model);
	if (yes)
		cfg.approve_auto = 1;
	cfg.verbose = verbose;
	umask(022);
	if (sandbox_setup(err, sizeof err) < 0) {
		fprintf(stderr, "claude: %s\n", err);
		return 1;
	}
	detect_screen();
	detect_tools();
	if (check)
		return sandbox_check();
	{
		/* the first time (and with --lockdown) the whole tree, after that the folders where new files appear */
		char mark[300];
		int full = lockdown;
		long n;
		snprintf(mark, sizeof mark, "%s/lockdown-done", cfg.state_dir);
		if (access(mark, F_OK) != 0)
			full = 1;
		if (full && cfg.can_drop && cfg.lockdown)
			say("Closing system files to Claude's commands (the first time takes a minute or two)...");
		n = sandbox_lockdown(full);
		if (full && cfg.can_drop && cfg.lockdown) {
			int fd = open(mark, O_WRONLY | O_CREAT | O_TRUNC, 0600);
			if (fd >= 0)
				close(fd);
			say("%ld permissions tightened. claude --check should now pass.", n);
		} else if (n > 0 && verbose) {
			say("(%ld permissions tightened)", n);
		}
		if (lockdown)
			return 0;
	}
	if (load_key() < 0) {
		fprintf(stderr, "claude: no API key. Put it in %s (one line, mode 0600, owned by root): on the PC, run\n"
			"  scripts/install-claude-key.sh (docs/CLAUDE-CLI.md), or here: echo KEY > %s; chmod 600 %s\n",
			cfg.key_file, cfg.key_file, cfg.key_file);
		return 1;
	}
	if (!cfg.can_drop)
		fprintf(stderr, "claude: WARNING: not running as root, so commands can't be moved to the sandbox user; they run as uid %d.\n",
			(int)getuid());

	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_sigint;
	sigaction(SIGINT, &sa, NULL);	/* no SA_RESTART: Ctrl-C ends a wait */
	signal(SIGPIPE, SIG_IGN);

	hc_init(&cl);
	cl.timeout_ms = 300000;		/* Claude may think for minutes between bytes (the stream has pings) */
	cl.user_agent = "dsix-claude/" CLAUDE_VERSION;
	cl.roots_file = cfg.roots;
	cl.verbose = verbose;
	cl.cancel = (volatile int *)&g_interrupted;
	set_proxy(proxy, sizeof proxy);
	snprintf(sessions_file, sizeof sessions_file, "%s/tls-sessions", cfg.state_dir);
	snprintf(conv_file, sizeof conv_file, "%s/conversation.json", cfg.state_dir);
	hc_sessions_load(&cl, sessions_file);

	tools = jnew(J_ARR);
	tools_declare(tools);
	make_system_prompt();
	messages = jnew(J_ARR);
	have_conv = cont && load_conversation() == 0;

	if (once) {
		int rc;
		add_user_text(once);
		rc = converse(have_conv ? jcount(messages) - 1 : 0);
		hc_sessions_save(&cl, sessions_file);
		return rc < 0 ? 1 : 0;
	}
	say("Claude on the DSi (%s, effort %s). Workspace: %s", cfg.model, cfg.effort[0] ? cfg.effort : "default", cfg.ws_real);
	if (have_conv)
		say("Continuing the last conversation (%d messages). /clear starts a new one.", jcount(messages));
	say("/help lists the commands.");
	for (;;) {
		sb msg;
		int n, retry = 0, mark;
		sb_init(&msg);
		printf("> ");
		fflush(stdout);
		for (;;) {
			n = read_line(line, sizeof line);
			if (n < 0)
				break;
			if (n > 0 && line[n - 1] == '\\') {	/* go on to the next line */
				sb_add(&msg, line, (size_t)n - 1);
				sb_addc(&msg, '\n');
				printf(". ");
				fflush(stdout);
				continue;
			}
			sb_add(&msg, line, (size_t)n);
			break;
		}
		if (n == -1) {
			sb_free(&msg);
			putchar('\n');
			break;
		}
		if (n == -2 || !msg.len) {
			sb_free(&msg);
			continue;
		}
		if (msg.p[0] == '/' || msg.p[0] == '!') {
			int quit = command(msg.p, &retry);
			sb_free(&msg);
			if (quit)
				break;
			if (!retry)
				continue;
			converse(jcount(messages) - 1);
			hc_sessions_save(&cl, sessions_file);
			continue;
		}
		mark = jcount(messages);
		add_user_text(msg.p);
		sb_free(&msg);
		/* a refusal takes back this message (and what came after it) */
		{
			jv *m = last_message();
			if (jcount(messages) == mark && m)	/* merged into the previous user message: keep that one */
				mark = jcount(messages);
		}
		converse(mark);
		hc_sessions_save(&cl, sessions_file);
	}
	hc_sessions_save(&cl, sessions_file);
	return 0;
}
