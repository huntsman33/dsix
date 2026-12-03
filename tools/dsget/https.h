/*
 * https.h: a small HTTP/1.1 client with TLS 1.2 (BearSSL), written for the DSi (docs/DSGET.md).
 *
 *  - keep-alive: connections stay open between requests to the same host, and a request on a connection the server has
 *    meanwhile closed is retried once on a new one
 *  - TLS session resumption (session IDs), within one run and, with hc_sessions_load/save, across runs
 *  - certificates checked against a PEM file of trusted roots (chain, signatures, dates, host name)
 *  - redirects, Content-Length and chunked bodies, a DNS cache, timeouts, an optional CONNECT proxy (for testing on a PC)
 *
 * dsget (dspkg's downloader) is the first user; the API also fits a client for a JSON API (POST with a body, streamed reply).
 * Licence: GPL-3.0-or-later (this repository). BearSSL (bearssl/) is MIT.
 */
#ifndef HTTPS_H
#define HTTPS_H

#include <stddef.h>
#include "bearssl.h"

#define HC_MAXCONN	4	/* open connections kept (GitHub downloads use two hosts) */
#define HC_MAXSESS	8	/* TLS sessions remembered */
#define HC_MAXDNS	8	/* host names remembered */
#define HC_URLMAX	2048	/* GitHub's redirect URLs are about 900 characters */

typedef struct hc_conn hc_conn;

typedef struct {
	char host[256];
	unsigned port;
	br_ssl_session_parameters p;
} hc_session;

/* a server certificate that once passed the full check: the next time the same host sends the same certificate (by SHA-256),
   the chain is not checked again until the certificate expires. Saves seconds per handshake on the DSi (github.com's chain needs
   a P-384 signature check: about 1.1 s at 134 MHz). */
typedef struct {
	char host[256];
	unsigned char hash[32];
	uint32_t days, secs;		/* the certificate's notAfter */
} hc_known;

#define HC_MAXKNOWN	8

typedef struct {
	/* settings (hc_init sets defaults) */
	int timeout_ms;			/* connect, and each read or write */
	int verbose;			/* 0 quiet, 1 timings and connections, 2 also headers */
	const char *user_agent;
	const char *proxy_host;		/* CONNECT proxy for https (testing on a PC), or NULL */
	unsigned proxy_port;
	const char *roots_file;		/* PEM roots, read the first time a chain must be checked (hc_load_roots reads now) */
	unsigned long min_time;
	volatile int *cancel;		/* when set and *cancel becomes non-zero, a wait cut short by a signal fails the request */		/* certificates are checked as of max(now, min_time): a clock left at 1970 can't pass expired ones */

	/* state */
	br_x509_trust_anchor *ta;
	size_t nta;
	hc_conn *conn[HC_MAXCONN];
	hc_session sess[HC_MAXSESS];
	int nsess;
	hc_known known[HC_MAXKNOWN];
	int nknown;
	int no_known;			/* 1: always check the whole chain */
	int n_known_hits;
	int roots_tried;
	char roots_err[256];
	struct { char host[256]; unsigned long addr; } dns[HC_MAXDNS];
	int ndns;
	unsigned long sess_used;	/* sessions loaded from a file and offered: for the verbose summary */

	/* counters */
	int n_connect, n_handshake, n_resumed, n_reused;
	long ms_connect, ms_handshake;

	char err[256];			/* the last error, for messages */
} hc_client;

typedef struct {
	hc_client *cl;
	hc_conn *c;
	int status;			/* HTTP status of the final response (after redirects) */
	long length;			/* Content-Length, or -1 */
	char location[HC_URLMAX];
	char ctype[128];		/* Content-Type */
	char url[HC_URLMAX];		/* the final URL */
	/* body state */
	long left;			/* bytes left in the body (or in the current chunk) */
	int chunked, nobody, done, close, eof_body;
} hc_resp;

/* hc_init: defaults; hc_load_roots: trusted roots from a PEM file (returns how many, or -1) */
void hc_init(hc_client *cl);
int hc_load_roots(hc_client *cl, const char *pem_file);
void hc_free(hc_client *cl);

/* sessions (and known certificates) saved across runs: a text file holding TLS master secrets, so keep it private (mode 0600) */
int hc_sessions_load(hc_client *cl, const char *file);
int hc_sessions_save(hc_client *cl, const char *file);

/*
 * hc_request: send METHOD URL with extra HEADERS (each ending "\r\n", or NULL) and BODY, read the response headers.
 * Follows up to 8 redirects when FOLLOW. Returns 0 (any status: check r->status) or -1 (cl->err says why).
 * Then read the body with hc_read until it returns 0, and call hc_end (which keeps the connection when it can).
 */
int hc_request(hc_client *cl, const char *method, const char *url, const char *headers,
	const void *body, size_t body_len, int follow, hc_resp *r);
long hc_read(hc_resp *r, void *buf, size_t len);	/* bytes, 0 at the end, -1 on error */
void hc_end(hc_resp *r);

/* convenience: GET following redirects */
int hc_get(hc_client *cl, const char *url, hc_resp *r);

const char *hc_tls_error(int err);	/* BearSSL error code as text */
long hc_ms(void);			/* a millisecond clock */

#endif
