/*
 * claude.h: shared pieces of the Claude CLI for the DSi (docs/CLAUDE-CLI.md).
 * Licence: GPL-3.0-or-later (this repository).
 */
#ifndef CLAUDE_H
#define CLAUDE_H

#include <signal.h>
#include "json.h"

#define CLAUDE_VERSION "1.0"

typedef struct {
	/* the API */
	char model[64];
	char effort[16];		/* low, medium, high, xhigh, max; "" = the model's default */
	long max_tokens;
	char api_url[256];
	int fallbacks;			/* server-side refusal fallbacks ("default") */
	char roots[256];		/* trusted root certificates (PEM) */
	char key_file[256];
	/* the sandbox */
	char workspace[256];		/* where the model may write; created and owned by the sandbox user */
	char ws_real[4096];		/* the same, with links resolved (realpath needs PATH_MAX) */
	int uid, gid;			/* the sandbox user (no name needed) */
	int can_drop;			/* 1 when running as root, so the sandbox user can be used */
	int cmd_timeout;		/* seconds per command */
	long fsize_kb;			/* largest file a sandboxed command may write */
	int nproc;			/* processes the sandbox user may have at once */
	int approve_auto;		/* 1: sandboxed commands run without asking */
	char shell[128];
	char editor[160];		/* for /edit: a command line, e.g. "busybox-modern vi" */
	/* where the CLI keeps its own files: root only, never visible to the sandbox user */
	char state_dir[256];
	int columns;			/* screen width for word wrapping (0: no wrapping) */
	int verbose;
	int lockdown;			/* 1: close files outside the workspace to the sandbox user (sandbox.c) */
	char lockdown_root[256];	/* "" (the real /), or a test tree */
} config;

extern config cfg;
extern volatile sig_atomic_t g_interrupted;	/* Ctrl-C */

/* sandbox.c */
int sandbox_setup(char *err, size_t emax);
int path_resolve(const char *in, char *out, size_t max, char *err, size_t emax);	/* 0 inside the workspace, 1 outside, -1 error */
int path_is_private(const char *resolved);	/* the CLI's own files (the API key): never readable or writable by tools */
void fs_as_sandbox(int on);			/* file operations as the sandbox user (setfsuid) */
int run_command(const char *cmd, int sandboxed, int timeout_s, int live, sb *out, int *timed_out);
int run_interactive(char *const argv[], int sandboxed);
int sandbox_check(void);				/* claude --check */
long sandbox_lockdown(int full);		/* close system files to the sandbox user; returns what changed */

/* tools.c */
void tools_declare(jv *tools);
jv *tool_run(const jv *use, int *is_error);	/* the tool_result content for one tool_use block */

/* claude.c */
int ask_user(const char *question, const char *choices);	/* returns the letter typed (lower case), or 0 */
void out_text(const char *s, size_t n);		/* model text, word wrapped */
void out_flush(void);
void say(const char *fmt, ...);			/* a CLI message on its own line */

#endif
