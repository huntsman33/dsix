/*
 * https.c: HTTP/1.1 over TLS 1.2 with BearSSL, for the DSi. See https.h and docs/DSGET.md.
 * Written for gcc 4.0.4 + uClibc (no MMU, no FPU): C99 at most, no floating point, no fork.
 * Licence: GPL-3.0-or-later (this repository).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <netdb.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include "https.h"

#ifndef HC_BUILD_TIME
#define HC_BUILD_TIME 1796256000UL	/* 2026-12-03; the build passes the real time */
#endif

/* the certificate checker: br_x509_minimal for the full check, with a short cut for a known server certificate */
typedef struct {
	const br_x509_class *vtable;
	br_x509_minimal_context *xc;
	hc_client *cl;
	const char *host;
	int idx, known, decode_ok;
	uint32_t now_days, now_secs;
	br_sha256_context h;
	unsigned char hash[32];
	br_x509_decoder_context dc;
	unsigned char *leaf;		/* the server's certificate, held back from the full checker until we know it is needed */
	uint32_t leaf_len, leaf_got;
} hc_x509;

struct hc_conn {
	hc_client *cl;
	hc_x509 kx;
	int fd, tls, busy, dead, nreq, sock_eof, timedout;
	char host[256];
	unsigned port;
	br_ssl_client_context sc;
	br_x509_minimal_context xc;
	br_sslio_context io;
	unsigned char rbuf[4096];
	size_t rpos, rlen;
	unsigned char iobuf[BR_SSL_BUFSIZE_MONO];	/* one TLS record each way, in turn: fine for request, then response */
};

/* TLS 1.2, forward secrecy (ECDHE) and AEAD only. ChaCha20 first: on a CPU without AES instructions it is the faster cipher, and
   constant-time; AES-GCM for servers that don't offer it (GitHub's download host, for one, may not). */
static const uint16_t suites[] = {
	BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
	BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
	BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
	BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
	BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
	BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384
};

long hc_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (long)(tv.tv_sec % 1000000) * 1000 + tv.tv_usec / 1000;
}

static void seterr(hc_client *cl, const char *fmt, const char *a, const char *b)
{
	snprintf(cl->err, sizeof cl->err, fmt, a ? a : "", b ? b : "");
}

static void vlog(hc_client *cl, int level, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
static void vlog(hc_client *cl, int level, const char *fmt, ...)
{
	va_list ap;
	if (cl->verbose < level)
		return;
	va_start(ap, fmt);
	fputs("  ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

/* "1.23" from milliseconds, without floating point */
static const char *secs(long ms, char *buf)
{
	if (ms < 0)
		ms = 0;
	sprintf(buf, "%ld.%02ld", ms / 1000, (ms % 1000) / 10);
	return buf;
}

const char *hc_tls_error(int err)
{
	static char buf[64];
	switch (err) {
	case BR_ERR_OK: return "no error";
	case BR_ERR_UNSUPPORTED_VERSION: return "server does not do TLS 1.2";
	case BR_ERR_BAD_MAC: return "bad record MAC";
	case BR_ERR_NO_RANDOM: return "no random source (/dev/urandom)";
	case BR_ERR_BAD_CIPHER_SUITE: return "no common cipher suite";
	case BR_ERR_BAD_SIGNATURE: return "bad handshake signature";
	case BR_ERR_IO: return "connection lost";
	case BR_ERR_UNEXPECTED: return "unexpected message";
	case BR_ERR_BAD_HANDSHAKE: return "bad handshake message";
	case BR_ERR_X509_EMPTY_CHAIN: return "certificate: server sent none";
	case BR_ERR_X509_BAD_SIGNATURE: return "certificate: bad signature";
	case BR_ERR_X509_TIME_UNKNOWN: return "certificate: no clock";
	case BR_ERR_X509_EXPIRED: return "certificate: expired or not yet valid (is the clock right?)";
	case BR_ERR_X509_DN_MISMATCH: return "certificate: chain names don't match";
	case BR_ERR_X509_BAD_SERVER_NAME: return "certificate: not for this host name";
	case BR_ERR_X509_CRITICAL_EXTENSION: return "certificate: unknown critical extension";
	case BR_ERR_X509_NOT_CA: return "certificate: issuer is not a CA";
	case BR_ERR_X509_FORBIDDEN_KEY_USAGE: return "certificate: key usage forbids this";
	case BR_ERR_X509_WEAK_PUBLIC_KEY: return "certificate: key too weak";
	case BR_ERR_X509_NOT_TRUSTED: return "certificate: not signed by a trusted root (dsget -C, or add it to /usr/share/dsget/roots.pem)";
	case BR_ERR_X509_UNSUPPORTED: return "certificate: unsupported algorithm";
	case BR_ERR_X509_LIMIT_EXCEEDED: return "certificate: chain too long";
	case BR_ERR_X509_WRONG_KEY_TYPE: return "certificate: wrong key type";
	}
	if (err >= BR_ERR_SEND_FATAL_ALERT)
		sprintf(buf, "we sent TLS alert %d", err - BR_ERR_SEND_FATAL_ALERT);
	else if (err >= BR_ERR_RECV_FATAL_ALERT)
		sprintf(buf, "server sent TLS alert %d", err - BR_ERR_RECV_FATAL_ALERT);
	else if (err >= BR_ERR_X509_OK)
		sprintf(buf, "certificate error %d", err);
	else
		sprintf(buf, "TLS error %d", err);
	return buf;
}

static const char *suite_name(unsigned s)
{
	switch (s) {
	case BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256: return "ECDHE-ECDSA-CHACHA20-POLY1305";
	case BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256: return "ECDHE-RSA-CHACHA20-POLY1305";
	case BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256: return "ECDHE-ECDSA-AES128-GCM";
	case BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256: return "ECDHE-RSA-AES128-GCM";
	case BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384: return "ECDHE-ECDSA-AES256-GCM";
	case BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384: return "ECDHE-RSA-AES256-GCM";
	}
	return "?";
}

/* ---- known certificates ---------------------------------------------------------------------------------------------------- */

static hc_known *known_find(hc_client *cl, const char *host, const unsigned char *hash)
{
	int i;
	for (i = 0; i < cl->nknown; i++)
		if (strcasecmp(cl->known[i].host, host) == 0 && memcmp(cl->known[i].hash, hash, 32) == 0)
			return &cl->known[i];
	return NULL;
}

static void known_store(hc_client *cl, const char *host, const unsigned char *hash, uint32_t days, uint32_t secs)
{
	hc_known *k = NULL;
	int i;
	for (i = 0; i < cl->nknown; i++)
		if (strcasecmp(cl->known[i].host, host) == 0)
			k = &cl->known[i];	/* one certificate per host: a new one replaces the old */
	if (!k) {
		if (cl->nknown == HC_MAXKNOWN) {
			memmove(&cl->known[0], &cl->known[1], (HC_MAXKNOWN - 1) * sizeof cl->known[0]);
			cl->nknown--;
		}
		k = &cl->known[cl->nknown++];
	}
	snprintf(k->host, sizeof k->host, "%s", host);
	memcpy(k->hash, hash, 32);
	k->days = days;
	k->secs = secs;
}

int hc_load_roots(hc_client *cl, const char *file);

/* the roots file, read once, when the first full chain check needs it (a known certificate or a resumed session doesn't) */
static void roots_needed(hc_client *cl)
{
	long t;
	char b[24];
	if (cl->nta || cl->roots_tried || !cl->roots_file)
		return;
	cl->roots_tried = 1;
	t = hc_ms();
	if (hc_load_roots(cl, cl->roots_file) < 0) {
		snprintf(cl->roots_err, sizeof cl->roots_err, "%s", cl->err);
		return;
	}
	vlog(cl, 1, "%d trusted roots from %s (%s s)", (int)cl->nta, cl->roots_file, secs(hc_ms() - t, b));
}

static void no_dn(void *ctx, const void *buf, size_t len)
{
	(void)ctx; (void)buf; (void)len;
}

#define KX(ctx) ((hc_x509 *)(void *)(ctx))

static void kx_start_chain(const br_x509_class **ctx, const char *server_name)
{
	hc_x509 *k = KX(ctx);
	k->idx = -1;
	k->known = 0;
	k->decode_ok = 0;
	k->host = server_name;
	free(k->leaf);
	k->leaf = NULL;
	k->xc->vtable->start_chain(&k->xc->vtable, server_name);
}

/* the full checker gets the roots now (it looks at them while it reads each certificate) */
static void kx_full(hc_x509 *k)
{
	roots_needed(k->cl);
	k->xc->trust_anchors = k->cl->ta;
	k->xc->trust_anchors_num = k->cl->nta;
}

static void kx_start_cert(const br_x509_class **ctx, uint32_t length)
{
	hc_x509 *k = KX(ctx);
	if (k->known)
		return;
	if (++k->idx == 0) {
		br_sha256_init(&k->h);
		br_x509_decoder_init(&k->dc, no_dn, NULL);
		k->leaf_len = length;
		k->leaf_got = 0;
		k->leaf = length <= 65536 ? malloc(length ? length : 1) : NULL;
		if (k->leaf)
			return;		/* held back: see kx_end_cert */
		kx_full(k);
	}
	k->xc->vtable->start_cert(&k->xc->vtable, length);
}

static void kx_append(const br_x509_class **ctx, const unsigned char *buf, size_t len)
{
	hc_x509 *k = KX(ctx);
	if (k->known)
		return;
	if (k->idx == 0) {
		br_sha256_update(&k->h, buf, len);
		br_x509_decoder_push(&k->dc, buf, len);
		if (k->leaf) {
			if (len > k->leaf_len - k->leaf_got)
				len = k->leaf_len - k->leaf_got;
			memcpy(k->leaf + k->leaf_got, buf, len);
			k->leaf_got += (uint32_t)len;
			return;
		}
	}
	k->xc->vtable->append(&k->xc->vtable, buf, len);
}

static void kx_end_cert(const br_x509_class **ctx)
{
	hc_x509 *k = KX(ctx);
	hc_known *kn;
	if (k->known)
		return;
	if (k->idx == 0) {
		br_sha256_out(&k->h, k->hash);
		k->decode_ok = br_x509_decoder_last_error(&k->dc) == 0 && br_x509_decoder_get_pkey(&k->dc) != NULL;
		kn = k->cl->no_known ? NULL : known_find(k->cl, k->host ? k->host : "", k->hash);
		/* known and not expired: the same bytes passed the full check before, for this host name */
		if (kn && k->decode_ok && k->leaf && k->leaf_got == k->leaf_len
				&& (k->now_days < kn->days || (k->now_days == kn->days && k->now_secs <= kn->secs))) {
			k->known = 1;
			free(k->leaf);
			k->leaf = NULL;
			return;
		}
		if (k->leaf) {		/* a full check after all: give the full checker the certificate */
			kx_full(k);
			k->xc->vtable->start_cert(&k->xc->vtable, k->leaf_len);
			k->xc->vtable->append(&k->xc->vtable, k->leaf, k->leaf_got);
			free(k->leaf);
			k->leaf = NULL;
		}
	}
	k->xc->vtable->end_cert(&k->xc->vtable);
}

static unsigned kx_end_chain(const br_x509_class **ctx)
{
	hc_x509 *k = KX(ctx);
	unsigned err;
	if (k->known) {
		k->cl->n_known_hits++;
		return 0;
	}
	err = k->xc->vtable->end_chain(&k->xc->vtable);
	if (err == 0 && k->decode_ok && k->host)
		known_store(k->cl, k->host, k->hash, k->dc.notafter_days, k->dc.notafter_seconds);
	return err;
}

static const br_x509_pkey *kx_get_pkey(const br_x509_class *const *ctx, unsigned *usages)
{
	hc_x509 *k = KX(ctx);
	if (k->known) {
		if (usages)
			*usages = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN;
		return br_x509_decoder_get_pkey(&k->dc);
	}
	return k->xc->vtable->get_pkey(&k->xc->vtable, usages);
}

static const br_x509_class kx_vtable = {
	sizeof(hc_x509), kx_start_chain, kx_start_cert, kx_append, kx_end_cert, kx_end_chain, kx_get_pkey
};

/* ---- setup -------------------------------------------------------------------------------------------------------------- */

void hc_init(hc_client *cl)
{
	memset(cl, 0, sizeof *cl);
	cl->timeout_ms = 30000;
	cl->user_agent = "dsget/1";
	cl->min_time = HC_BUILD_TIME;
}

/* growable byte buffer for the PEM and DN callbacks */
typedef struct { unsigned char *p; size_t len, cap; int oom; } gbuf;

static void gbuf_add(void *ctx, const void *data, size_t len)
{
	gbuf *g = ctx;
	if (g->oom)
		return;
	if (g->len + len > g->cap) {
		size_t n = g->cap ? g->cap * 2 : 1024;
		unsigned char *q;
		while (n < g->len + len)
			n *= 2;
		q = realloc(g->p, n);
		if (!q) {
			g->oom = 1;
			return;
		}
		g->p = q;
		g->cap = n;
	}
	memcpy(g->p + g->len, data, len);
	g->len += len;
}

static void *dup_bytes(const void *p, size_t n)
{
	void *q = malloc(n ? n : 1);
	if (q)
		memcpy(q, p, n);
	return q;
}

/* one DER certificate -> one trust anchor (its subject DN and public key) */
static int add_anchor(hc_client *cl, const unsigned char *der, size_t len)
{
	br_x509_decoder_context dc;
	gbuf dn;
	br_x509_pkey *pk;
	br_x509_trust_anchor *ta, *nt;

	memset(&dn, 0, sizeof dn);
	br_x509_decoder_init(&dc, gbuf_add, &dn);
	br_x509_decoder_push(&dc, der, len);
	pk = br_x509_decoder_get_pkey(&dc);
	if (pk == NULL || dn.oom) {
		free(dn.p);
		return -1;
	}
	nt = realloc(cl->ta, (cl->nta + 1) * sizeof *cl->ta);
	if (!nt) {
		free(dn.p);
		return -1;
	}
	cl->ta = nt;
	ta = &cl->ta[cl->nta];
	memset(ta, 0, sizeof *ta);
	ta->dn.data = dn.p;
	ta->dn.len = dn.len;
	ta->flags = BR_X509_TA_CA;	/* everything in the roots file is a root CA */
	ta->pkey.key_type = pk->key_type;
	if (pk->key_type == BR_KEYTYPE_RSA) {
		ta->pkey.key.rsa.n = dup_bytes(pk->key.rsa.n, pk->key.rsa.nlen);
		ta->pkey.key.rsa.nlen = pk->key.rsa.nlen;
		ta->pkey.key.rsa.e = dup_bytes(pk->key.rsa.e, pk->key.rsa.elen);
		ta->pkey.key.rsa.elen = pk->key.rsa.elen;
	} else if (pk->key_type == BR_KEYTYPE_EC) {
		ta->pkey.key.ec.curve = pk->key.ec.curve;
		ta->pkey.key.ec.q = dup_bytes(pk->key.ec.q, pk->key.ec.qlen);
		ta->pkey.key.ec.qlen = pk->key.ec.qlen;
	} else {
		free(dn.p);
		return -1;
	}
	cl->nta++;
	return 0;
}

int hc_load_roots(hc_client *cl, const char *file)
{
	FILE *f;
	gbuf pem, der;
	br_pem_decoder_context pc;
	const unsigned char *p;
	size_t left;
	int inobj = 0, iscert = 0, bad = 0, extra_nl = 1;
	char chunk[4096];
	size_t n;

	f = fopen(file, "r");
	if (!f) {
		seterr(cl, "can't read %s: %s", file, strerror(errno));
		return -1;
	}
	memset(&pem, 0, sizeof pem);
	while ((n = fread(chunk, 1, sizeof chunk, f)) > 0)
		gbuf_add(&pem, chunk, n);
	fclose(f);
	if (pem.oom) {
		free(pem.p);
		seterr(cl, "out of memory reading %s%s", file, NULL);
		return -1;
	}
	memset(&der, 0, sizeof der);
	br_pem_decoder_init(&pc);
	p = pem.p;
	left = pem.len;
	while (left > 0) {
		size_t used = br_pem_decoder_push(&pc, p, left);
		p += used;
		left -= used;
		switch (br_pem_decoder_event(&pc)) {
		case BR_PEM_BEGIN_OBJ:
			iscert = strcmp(br_pem_decoder_name(&pc), "CERTIFICATE") == 0
				|| strcmp(br_pem_decoder_name(&pc), "X509 CERTIFICATE") == 0;
			der.len = 0;
			br_pem_decoder_setdest(&pc, gbuf_add, &der);
			inobj = 1;
			break;
		case BR_PEM_END_OBJ:
			if (inobj && iscert && !der.oom && add_anchor(cl, der.p, der.len) < 0)
				bad++;
			inobj = 0;
			break;
		case BR_PEM_ERROR:
			bad++;
			left = 0;
			break;
		}
		if (left == 0 && extra_nl) {	/* a last line without its newline */
			extra_nl = 0;
			p = (const unsigned char *)"\n";
			left = 1;
		}
	}
	free(pem.p);
	free(der.p);
	if (bad)
		fprintf(stderr, "dsget: %s: %d certificate(s) could not be read\n", file, bad);
	if (cl->nta == 0) {
		seterr(cl, "no certificates in %s%s", file, NULL);
		return -1;
	}
	return (int)cl->nta;
}

/* ---- sessions ------------------------------------------------------------------------------------------------------------ */

static hc_session *sess_find(hc_client *cl, const char *host, unsigned port)
{
	int i;
	for (i = 0; i < cl->nsess; i++)
		if (cl->sess[i].port == port && strcasecmp(cl->sess[i].host, host) == 0)
			return &cl->sess[i];
	return NULL;
}

static void sess_store(hc_client *cl, const char *host, unsigned port, const br_ssl_session_parameters *p)
{
	hc_session *s = sess_find(cl, host, port);
	if (!s) {
		if (cl->nsess == HC_MAXSESS) {	/* drop the oldest */
			memmove(&cl->sess[0], &cl->sess[1], (HC_MAXSESS - 1) * sizeof cl->sess[0]);
			cl->nsess--;
		}
		s = &cl->sess[cl->nsess++];
		snprintf(s->host, sizeof s->host, "%s", host);
		s->port = port;
	}
	s->p = *p;
}

static void hex_out(FILE *f, const unsigned char *p, size_t n)
{
	while (n--)
		fprintf(f, "%02x", *p++);
}

static int hex_in(const char *s, unsigned char *out, size_t max)
{
	size_t n = 0;
	while (s[0] && s[1] && n < max) {
		unsigned v;
		if (sscanf(s, "%2x", &v) != 1)
			return -1;
		out[n++] = (unsigned char)v;
		s += 2;
	}
	return (int)n;
}

/* lines: HOST PORT VERSION SUITE SESSION-ID MASTER-SECRET (hex) */
int hc_sessions_load(hc_client *cl, const char *file)
{
	FILE *f = fopen(file, "r");
	char line[512], host[256], id[80], ms[112];
	unsigned port, ver, suite;
	int n = 0;

	if (!f)
		return 0;
	while (fgets(line, sizeof line, f)) {
		br_ssl_session_parameters p;
		int idl;
		memset(&p, 0, sizeof p);
		if (strncmp(line, "cert ", 5) == 0) {	/* cert HOST SHA-256 NOTAFTER-DAYS NOTAFTER-SECONDS */
			unsigned long d, sc;
			unsigned char hb[32];
			if (sscanf(line + 5, "%255s %79s %lu %lu", host, id, &d, &sc) == 4 && hex_in(id, hb, 32) == 32)
				known_store(cl, host, hb, (uint32_t)d, (uint32_t)sc);
			n++;
			continue;
		}
		if (sscanf(line, "%255s %u %x %x %79s %111s", host, &port, &ver, &suite, id, ms) != 6)
			continue;
		idl = hex_in(id, p.session_id, sizeof p.session_id);
		if (idl <= 0 || hex_in(ms, p.master_secret, sizeof p.master_secret) != 48)
			continue;
		p.session_id_len = (unsigned char)idl;
		p.version = (uint16_t)ver;
		p.cipher_suite = (uint16_t)suite;
		sess_store(cl, host, port, &p);
		n++;
	}
	fclose(f);
	return n;
}

int hc_sessions_save(hc_client *cl, const char *file)
{
	char tmp[512];
	int fd, i;
	FILE *f;

	snprintf(tmp, sizeof tmp, "%s.new", file);
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);	/* master secrets: owner only */
	if (fd < 0)
		return -1;
	f = fdopen(fd, "w");
	if (!f) {
		close(fd);
		return -1;
	}
	for (i = 0; i < cl->nsess; i++) {
		hc_session *s = &cl->sess[i];
		if (s->p.session_id_len == 0)
			continue;
		fprintf(f, "%s %u %04x %04x ", s->host, s->port, s->p.version, s->p.cipher_suite);
		hex_out(f, s->p.session_id, s->p.session_id_len);
		fputc(' ', f);
		hex_out(f, s->p.master_secret, 48);
		fputc('\n', f);
	}
	for (i = 0; i < cl->nknown; i++) {
		fprintf(f, "cert %s ", cl->known[i].host);
		hex_out(f, cl->known[i].hash, 32);
		fprintf(f, " %lu %lu\n", (unsigned long)cl->known[i].days, (unsigned long)cl->known[i].secs);
	}
	if (fclose(f) != 0) {
		unlink(tmp);
		return -1;
	}
	return rename(tmp, file);
}

/* ---- sockets ------------------------------------------------------------------------------------------------------------- */

static int resolve(hc_client *cl, const char *host, struct in_addr *a)
{
	struct hostent *he;
	int i;

	for (i = 0; i < cl->ndns; i++)
		if (strcasecmp(cl->dns[i].host, host) == 0) {
			a->s_addr = cl->dns[i].addr;
			return 0;
		}
	if (inet_aton(host, a))
		return 0;
	he = gethostbyname(host);
	if (!he || he->h_addrtype != AF_INET || !he->h_addr_list[0]) {
		seterr(cl, "can't find host %s%s", host, NULL);
		return -1;
	}
	memcpy(a, he->h_addr_list[0], sizeof *a);
	if (cl->ndns < HC_MAXDNS) {
		snprintf(cl->dns[cl->ndns].host, sizeof cl->dns[0].host, "%s", host);
		cl->dns[cl->ndns].addr = a->s_addr;
		cl->ndns++;
	}
	return 0;
}

static int wait_fd(hc_client *cl, int fd, int events, int ms)
{
	struct pollfd p;
	int r;
	for (;;) {
		p.fd = fd;
		p.events = events;
		p.revents = 0;
		r = poll(&p, 1, ms);
		if (r < 0 && errno == EINTR) {
			if (cl && cl->cancel && *cl->cancel)
				return -1;	/* the program was told to stop (Ctrl-C in the Claude CLI) */
			continue;
		}
		return r;	/* 1 ready, 0 timeout, -1 error */
	}
}

static int tcp_connect(hc_client *cl, const char *host, unsigned port)
{
	struct sockaddr_in sa;
	int fd, fl, e = 0, one = 1;
	socklen_t el = sizeof e;

	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_port = htons((unsigned short)port);
	if (resolve(cl, host, &sa.sin_addr) < 0)
		return -1;
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		seterr(cl, "socket: %s%s", strerror(errno), NULL);
		return -1;
	}
	fl = fcntl(fd, F_GETFL, 0);
	fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
		if (errno != EINPROGRESS) {
			seterr(cl, "connect to %s: %s", host, strerror(errno));
			close(fd);
			return -1;
		}
		if (wait_fd(cl, fd, POLLOUT, cl->timeout_ms) <= 0) {
			seterr(cl, "connect to %s: timed out%s", host, NULL);
			close(fd);
			return -1;
		}
		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) < 0 || e != 0) {
			seterr(cl, "connect to %s: %s", host, strerror(e ? e : errno));
			close(fd);
			return -1;
		}
	}
	fcntl(fd, F_SETFL, fl);
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	return fd;
}

/* low-level I/O for BearSSL (and plain HTTP): -1 on error, end of stream or timeout */
static int sock_read(void *ctx, unsigned char *buf, size_t len)
{
	hc_conn *c = ctx;
	for (;;) {
		ssize_t n;
		int w = wait_fd(c->cl, c->fd, POLLIN, c->cl->timeout_ms);
		if (w == 0) {
			c->timedout = 1;
			return -1;
		}
		if (w < 0)
			return -1;
		n = read(c->fd, buf, len);
		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (n == 0)
			c->sock_eof = 1;
		return n > 0 ? (int)n : -1;
	}
}

static int sock_write(void *ctx, const unsigned char *buf, size_t len)
{
	hc_conn *c = ctx;
	for (;;) {
		ssize_t n;
		int w = wait_fd(c->cl, c->fd, POLLOUT, c->cl->timeout_ms);
		if (w == 0) {
			c->timedout = 1;
			return -1;
		}
		if (w < 0)
			return -1;
		n = write(c->fd, buf, len);
		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		return n > 0 ? (int)n : -1;
	}
}

/* CONNECT through a proxy (testing on a PC behind one) */
static int proxy_tunnel(hc_client *cl, int fd, const char *host, unsigned port)
{
	char req[600], line[512];
	int n = 0, status = 0, lines = 0;
	hc_conn tmp;

	memset(&tmp, 0, sizeof tmp);
	tmp.fd = fd;
	tmp.cl = cl;
	n = snprintf(req, sizeof req, "CONNECT %s:%u HTTP/1.1\r\nHost: %s:%u\r\n\r\n", host, port, host, port);
	if (sock_write(&tmp, (unsigned char *)req, n) != n) {
		seterr(cl, "proxy: write failed%s%s", NULL, NULL);
		return -1;
	}
	/* read the reply a byte at a time, so nothing of the TLS stream is consumed */
	n = 0;
	for (;;) {
		unsigned char ch;
		if (sock_read(&tmp, &ch, 1) != 1) {
			seterr(cl, "proxy: no reply%s%s", NULL, NULL);
			return -1;
		}
		if (ch == '\r')
			continue;
		if (ch != '\n') {
			if (n < (int)sizeof line - 1)
				line[n++] = ch;
			continue;
		}
		line[n] = 0;
		if (lines++ == 0)
			sscanf(line, "HTTP/%*s %d", &status);
		if (n == 0)
			break;
		n = 0;
	}
	if (status != 200) {
		snprintf(line, sizeof line, "%d", status);
		seterr(cl, "proxy refused the tunnel (HTTP %s)%s", line, NULL);
		return -1;
	}
	return 0;
}

/* ---- connections --------------------------------------------------------------------------------------------------------- */

static void conn_close(hc_client *cl, hc_conn *c)
{
	int i;
	for (i = 0; i < HC_MAXCONN; i++)
		if (cl->conn[i] == c)
			cl->conn[i] = NULL;
	if (c->fd >= 0)
		close(c->fd);
	free(c->kx.leaf);
	free(c);
}

static void tls_setup(hc_conn *c)
{
	hc_client *cl = c->cl;
	br_ssl_client_context *sc = &c->sc;
	br_x509_minimal_context *xc = &c->xc;
	unsigned long t = (unsigned long)time(NULL);
	unsigned char seed[48];
	int fd, got = 0;
	long ms;

	br_ssl_client_zero(sc);
	br_ssl_engine_set_versions(&sc->eng, BR_TLS12, BR_TLS12);
	br_ssl_engine_set_suites(&sc->eng, suites, sizeof suites / sizeof suites[0]);

	br_x509_minimal_init(xc, &br_sha256_vtable, cl->ta, cl->nta);
	br_x509_minimal_set_rsa(xc, br_rsa_i31_pkcs1_vrfy);
	br_x509_minimal_set_ecdsa(xc, &br_ec_all_m31, br_ecdsa_i31_vrfy_asn1);
	br_ssl_engine_set_rsavrfy(&sc->eng, br_rsa_i31_pkcs1_vrfy);
	br_ssl_engine_set_ec(&sc->eng, &br_ec_all_m31);
	br_ssl_engine_set_ecdsa(&sc->eng, br_ecdsa_i31_vrfy_asn1);

	br_ssl_engine_set_hash(&sc->eng, br_sha256_ID, &br_sha256_vtable);
	br_ssl_engine_set_hash(&sc->eng, br_sha384_ID, &br_sha384_vtable);
	br_ssl_engine_set_hash(&sc->eng, br_sha512_ID, &br_sha512_vtable);
	br_x509_minimal_set_hash(xc, br_sha256_ID, &br_sha256_vtable);
	br_x509_minimal_set_hash(xc, br_sha384_ID, &br_sha384_vtable);
	br_x509_minimal_set_hash(xc, br_sha512_ID, &br_sha512_vtable);
	br_ssl_engine_set_prf_sha256(&sc->eng, &br_tls12_sha256_prf);
	br_ssl_engine_set_prf_sha384(&sc->eng, &br_tls12_sha384_prf);

	br_ssl_engine_set_chapol(&sc->eng, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
	br_ssl_engine_set_chacha20(&sc->eng, &br_chacha20_ct_run);
	br_ssl_engine_set_poly1305(&sc->eng, &br_poly1305_ctmul32_run);
	br_ssl_engine_set_gcm(&sc->eng, &br_sslrec_in_gcm_vtable, &br_sslrec_out_gcm_vtable);
	br_ssl_engine_set_aes_ctr(&sc->eng, &br_aes_ct_ctr_vtable);
	br_ssl_engine_set_ghash(&sc->eng, &br_ghash_ctmul32);

	c->kx.vtable = &kx_vtable;
	c->kx.xc = xc;
	c->kx.cl = cl;
	br_ssl_engine_set_x509(&sc->eng, &c->kx.vtable);
	br_ssl_engine_set_buffer(&sc->eng, c->iobuf, sizeof c->iobuf, 0);

	/* certificates are checked as of now, or of min_time if the clock is behind it (a DSi whose clock was never set) */
	if (t < cl->min_time) {
		vlog(cl, 1, "clock is behind the build date: checking certificates as of the build date");
		t = cl->min_time;
	}
	br_x509_minimal_set_time(xc, (uint32_t)(t / 86400UL + 719528UL), (uint32_t)(t % 86400UL));
	c->kx.now_days = (uint32_t)(t / 86400UL + 719528UL);
	c->kx.now_secs = (uint32_t)(t % 86400UL);

	/* randomness: /dev/urandom, plus the clock (BearSSL also reads /dev/urandom itself) */
	fd = open("/dev/urandom", O_RDONLY);
	if (fd >= 0) {
		got = read(fd, seed, 32);
		close(fd);
	}
	if (got == 32)
		br_ssl_engine_inject_entropy(&sc->eng, seed, 32);
	ms = hc_ms();
	memcpy(seed, &t, sizeof t);
	memcpy(seed + 8, &ms, sizeof ms);
	memcpy(seed + 16, &c, sizeof c);
	br_ssl_engine_inject_entropy(&sc->eng, seed, 24);
}

static hc_conn *conn_open(hc_client *cl, int tls, const char *host, unsigned port)
{
	hc_conn *c;
	long t0, t1;
	char b1[24], b2[24];

	c = calloc(1, sizeof *c);
	if (!c) {
		seterr(cl, "out of memory%s%s", NULL, NULL);
		return NULL;
	}
	c->cl = cl;
	c->tls = tls;
	c->port = port;
	snprintf(c->host, sizeof c->host, "%s", host);
	t0 = hc_ms();
	if (tls && cl->proxy_host) {
		c->fd = tcp_connect(cl, cl->proxy_host, cl->proxy_port);
		if (c->fd >= 0 && proxy_tunnel(cl, c->fd, host, port) < 0) {
			close(c->fd);
			c->fd = -1;
		}
	} else {
		c->fd = tcp_connect(cl, host, port);
	}
	if (c->fd < 0) {
		free(c);
		return NULL;
	}
	t1 = hc_ms();
	cl->n_connect++;
	cl->ms_connect += t1 - t0;
	if (tls) {
		hc_session *s;
		br_ssl_session_parameters p;
		int offered = 0, resumed, err;

		if (cl->nta == 0 && !cl->roots_file) {
			seterr(cl, "no trusted roots loaded%s%s", NULL, NULL);
			conn_close(cl, c);
			return NULL;
		}
		tls_setup(c);
		s = sess_find(cl, host, port);
		if (s && s->p.session_id_len) {
			br_ssl_engine_set_session_parameters(&c->sc.eng, &s->p);
			offered = 1;
		}
		if (!br_ssl_client_reset(&c->sc, host, offered)) {
			seterr(cl, "TLS setup: %s%s", hc_tls_error(br_ssl_engine_last_error(&c->sc.eng)), NULL);
			conn_close(cl, c);
			return NULL;
		}
		br_sslio_init(&c->io, &c->sc.eng, sock_read, c, sock_write, c);
		if (br_sslio_flush(&c->io) < 0) {	/* runs the handshake */
			err = br_ssl_engine_last_error(&c->sc.eng);
			if (cl->roots_err[0])
				seterr(cl, "%s%s", cl->roots_err, NULL);
			else if (c->timedout)
				seterr(cl, "%s: TLS handshake timed out%s", host, NULL);
			else
				seterr(cl, "%s: %s", host, hc_tls_error(err));
			conn_close(cl, c);
			return NULL;
		}
		br_ssl_engine_get_session_parameters(&c->sc.eng, &p);
		resumed = offered && p.session_id_len == s->p.session_id_len
			&& memcmp(p.session_id, s->p.session_id, p.session_id_len) == 0;
		sess_store(cl, host, port, &p);
		cl->n_handshake++;
		if (resumed)
			cl->n_resumed++;
		cl->ms_handshake += hc_ms() - t1;
		vlog(cl, 1, "%s: connect %s s, TLS %s s (%s%s, %s)", host, secs(t1 - t0, b1), secs(hc_ms() - t1, b2),
			resumed ? "resumed" : offered ? "new session, resume refused" : "new session",
			resumed ? "" : c->kx.known ? ", known certificate" : ", chain checked", suite_name(p.cipher_suite));
	} else {
		vlog(cl, 1, "%s: connect %s s (plain HTTP)", host, secs(t1 - t0, b1));
	}
	return c;
}

/* an idle connection the server has closed shows as readable (end of stream or a close_notify) */
static int conn_stale(hc_conn *c)
{
	return c->dead || c->rpos < c->rlen || wait_fd(NULL, c->fd, POLLIN, 0) != 0;
}

static hc_conn *conn_get(hc_client *cl, int tls, const char *host, unsigned port, int *reused)
{
	int i, slot = -1;
	hc_conn *c;

	*reused = 0;
	for (i = 0; i < HC_MAXCONN; i++) {
		c = cl->conn[i];
		if (!c || c->busy || c->tls != tls || c->port != port || strcasecmp(c->host, host) != 0)
			continue;
		if (conn_stale(c)) {
			vlog(cl, 1, "%s: the server closed the idle connection", host);
			conn_close(cl, c);
			continue;
		}
		c->busy = 1;
		*reused = 1;
		cl->n_reused++;
		return c;
	}
	for (i = 0; i < HC_MAXCONN && slot < 0; i++)
		if (!cl->conn[i])
			slot = i;
	for (i = 0; i < HC_MAXCONN && slot < 0; i++)
		if (!cl->conn[i]->busy) {	/* full: close an idle one */
			conn_close(cl, cl->conn[i]);
			slot = i;
		}
	if (slot < 0) {
		seterr(cl, "too many open connections%s%s", NULL, NULL);
		return NULL;
	}
	c = conn_open(cl, tls, host, port);
	if (!c)
		return NULL;
	c->busy = 1;
	cl->conn[slot] = c;
	return c;
}

void hc_free(hc_client *cl)
{
	size_t i;
	int j;
	for (j = 0; j < HC_MAXCONN; j++)
		if (cl->conn[j])
			conn_close(cl, cl->conn[j]);
	for (i = 0; i < cl->nta; i++) {
		br_x509_trust_anchor *ta = &cl->ta[i];
		free(ta->dn.data);
		if (ta->pkey.key_type == BR_KEYTYPE_RSA) {
			free(ta->pkey.key.rsa.n);
			free(ta->pkey.key.rsa.e);
		} else {
			free(ta->pkey.key.ec.q);
		}
	}
	free(cl->ta);
	cl->ta = NULL;
	cl->nta = 0;
}

/* ---- byte streams over a connection -------------------------------------------------------------------------------------- */

static int c_write(hc_conn *c, const void *data, size_t len)
{
	const unsigned char *p = data;
	if (c->tls)
		return br_sslio_write_all(&c->io, data, len);
	while (len > 0) {
		int n = sock_write(c, p, len);
		if (n < 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

static int c_flush(hc_conn *c)
{
	return c->tls ? br_sslio_flush(&c->io) : 0;
}

/* >0 bytes, 0 end of stream, -1 error */
static long c_rawread(hc_conn *c, void *buf, size_t len)
{
	int n;
	if (!c->tls) {
		n = sock_read(c, buf, len);
		return n > 0 ? n : (c->sock_eof ? 0 : -1);
	}
	n = br_sslio_read(&c->io, buf, len);
	if (n > 0)
		return n;
	/* a close_notify, or the server dropping TCP without one (common): both end the stream; timeouts and TLS errors don't */
	if (br_ssl_engine_current_state(&c->sc.eng) == BR_SSL_CLOSED) {
		int err = br_ssl_engine_last_error(&c->sc.eng);
		if (err == BR_ERR_OK || (err == BR_ERR_IO && c->sock_eof && !c->timedout))
			return 0;
	}
	return -1;
}

static long c_read(hc_conn *c, void *buf, size_t len)
{
	if (c->rpos < c->rlen) {
		size_t n = c->rlen - c->rpos;
		if (n > len)
			n = len;
		memcpy(buf, c->rbuf + c->rpos, n);
		c->rpos += n;
		return (long)n;
	}
	return c_rawread(c, buf, len);
}

/* one line without its CR LF; -1 at the end of the stream or on error. Over-long lines are cut. */
static int c_getline(hc_conn *c, char *line, size_t max)
{
	size_t n = 0;
	for (;;) {
		unsigned char ch;
		if (c->rpos == c->rlen) {
			long r = c_rawread(c, c->rbuf, sizeof c->rbuf);
			if (r <= 0)
				return -1;
			c->rpos = 0;
			c->rlen = (size_t)r;
		}
		ch = c->rbuf[c->rpos++];
		if (ch == '\n') {
			if (n > 0 && line[n - 1] == '\r')
				n--;
			line[n] = 0;
			return (int)n;
		}
		if (n < max - 1)
			line[n++] = (char)ch;
	}
}

/* ---- HTTP ---------------------------------------------------------------------------------------------------------------- */

static int parse_url(const char *url, int *tls, char *host, size_t hmax, unsigned *port, char *path, size_t pmax)
{
	const char *p, *h;
	size_t hl;

	if (strncasecmp(url, "https://", 8) == 0) {
		*tls = 1;
		*port = 443;
		p = url + 8;
	} else if (strncasecmp(url, "http://", 7) == 0) {
		*tls = 0;
		*port = 80;
		p = url + 7;
	} else {
		return -1;
	}
	h = p;
	while (*p && *p != '/' && *p != '?' && *p != ':' && *p != '#')
		p++;
	hl = (size_t)(p - h);
	if (hl == 0 || hl >= hmax)
		return -1;
	memcpy(host, h, hl);
	host[hl] = 0;
	if (*p == ':') {
		*port = (unsigned)strtoul(p + 1, (char **)&p, 10);
		if (*port == 0 || *port > 65535)
			return -1;
	}
	if (*p == '/')
		snprintf(path, pmax, "%s", p);
	else
		snprintf(path, pmax, "/%s", p);
	if (strchr(path, '#'))
		*strchr(path, '#') = 0;
	return strlen(path) >= pmax - 1 ? -1 : 0;
}

/* LOC relative to BASE -> OUT */
static void resolve_location(const char *base, const char *loc, char *out, size_t max)
{
	const char *s;
	size_t n;

	if (strncasecmp(loc, "http://", 7) == 0 || strncasecmp(loc, "https://", 8) == 0) {
		snprintf(out, max, "%s", loc);
		return;
	}
	s = strstr(base, "://");
	s = s ? s + 3 : base;
	if (loc[0] == '/' && loc[1] == '/') {	/* same scheme */
		n = (size_t)(strstr(base, "://") - base) + 1;
		snprintf(out, max, "%.*s%s", (int)n, base, loc);
		return;
	}
	while (*s && *s != '/' && *s != '?')
		s++;
	if (loc[0] == '/') {			/* same host */
		snprintf(out, max, "%.*s%s", (int)(s - base), base, loc);
		return;
	}
	/* same directory */
	n = (size_t)(s - base);
	{
		const char *q = strchr(s, '?'), *e = q ? q : s + strlen(s), *sl = e;
		while (sl > s && sl[-1] != '/')
			sl--;
		n = (size_t)(sl - base);
		if (sl == s) {
			snprintf(out, max, "%.*s/%s", (int)n, base, loc);
			return;
		}
	}
	snprintf(out, max, "%.*s%s", (int)n, base, loc);
}

static int send_request(hc_conn *c, const char *method, const char *path, const char *headers,
	const void *body, size_t blen)
{
	hc_client *cl = c->cl;
	char *req;
	size_t max = strlen(path) + (headers ? strlen(headers) : 0) + 512 + strlen(c->host);
	int n, r;
	char hp[300];

	req = malloc(max);
	if (!req)
		return -1;
	if ((c->tls && c->port == 443) || (!c->tls && c->port == 80))
		snprintf(hp, sizeof hp, "%s", c->host);
	else
		snprintf(hp, sizeof hp, "%s:%u", c->host, c->port);
	n = snprintf(req, max, "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\n%s", method, path, hp,
		cl->user_agent, headers ? headers : "");
	if (body || strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0)
		n += snprintf(req + n, max - n, "Content-Length: %lu\r\n", (unsigned long)blen);
	n += snprintf(req + n, max - n, "\r\n");
	if (cl->verbose >= 2)
		fprintf(stderr, "> %.*s", n, req);
	r = c_write(c, req, (size_t)n);
	free(req);
	if (r == 0 && body && blen)
		r = c_write(c, body, blen);
	if (r == 0)
		r = c_flush(c);
	return r;
}

static int has_token(const char *v, const char *tok)
{
	size_t n = strlen(tok);
	while (*v) {
		while (*v == ' ' || *v == '\t' || *v == ',')
			v++;
		if (strncasecmp(v, tok, n) == 0 && (v[n] == 0 || v[n] == ',' || v[n] == ' ' || v[n] == ';'))
			return 1;
		while (*v && *v != ',')
			v++;
	}
	return 0;
}

/* 0 ok, -2 nothing came back (a stale connection: worth one retry), -1 error */
static int read_head(hc_conn *c, hc_resp *r, const char *method)
{
	hc_client *cl = c->cl;
	char line[HC_URLMAX + 64];
	int minor, first = 1, keepalive;

	for (;;) {			/* skips 100 Continue and other 1xx */
		if (c_getline(c, line, sizeof line) < 0) {
			if (first) {
				seterr(cl, "%s: connection closed before a reply%s", c->host, NULL);
				return -2;
			}
			seterr(cl, "%s: reply cut short%s", c->host, NULL);
			return -1;
		}
		first = 0;
		if (sscanf(line, "HTTP/1.%d %d", &minor, &r->status) != 2) {
			seterr(cl, "%s: not an HTTP reply%s", c->host, NULL);
			return -1;
		}
		if (cl->verbose >= 2)
			fprintf(stderr, "< %s\n", line);
		r->length = -1;
		r->chunked = 0;
		r->location[0] = 0;
		r->ctype[0] = 0;
		keepalive = minor >= 1;
		r->close = 0;
		for (;;) {
			char *v;
			if (c_getline(c, line, sizeof line) < 0) {
				seterr(cl, "%s: reply headers cut short%s", c->host, NULL);
				return -1;
			}
			if (line[0] == 0)
				break;
			if (cl->verbose >= 2)
				fprintf(stderr, "< %s\n", line);
			v = strchr(line, ':');
			if (!v)
				continue;
			*v++ = 0;
			while (*v == ' ' || *v == '\t')
				v++;
			if (strcasecmp(line, "Content-Length") == 0)
				r->length = strtol(v, NULL, 10);
			else if (strcasecmp(line, "Transfer-Encoding") == 0)
				r->chunked = has_token(v, "chunked");
			else if (strcasecmp(line, "Connection") == 0) {
				if (has_token(v, "close"))
					r->close = 1;
				if (has_token(v, "keep-alive"))
					keepalive = 1;
			} else if (strcasecmp(line, "Location") == 0)
				snprintf(r->location, sizeof r->location, "%s", v);
			else if (strcasecmp(line, "Content-Type") == 0)
				snprintf(r->ctype, sizeof r->ctype, "%s", v);
		}
		if (r->status >= 100 && r->status < 200 && r->status != 101)
			continue;
		break;
	}
	if (!keepalive)
		r->close = 1;
	r->done = r->eof_body = 0;
	r->left = 0;
	r->nobody = strcmp(method, "HEAD") == 0 || r->status == 204 || r->status == 304 || r->status < 200;
	if (r->nobody)
		r->done = 1;
	else if (r->chunked)
		r->length = -1;
	else if (r->length >= 0) {
		r->left = r->length;
		if (r->left == 0)
			r->done = 1;
	} else {
		r->eof_body = 1;	/* until the server closes */
		r->close = 1;
	}
	return 0;
}

long hc_read(hc_resp *r, void *buf, size_t len)
{
	hc_conn *c = r->c;
	char line[128];
	long n;

	if (r->done)
		return 0;
	if (!c || c->dead)
		return -1;
	if (r->chunked && r->left == 0) {
		if (c_getline(c, line, sizeof line) < 0)
			goto fail;
		r->left = strtol(line, NULL, 16);
		if (r->left < 0)
			goto fail;
		if (r->left == 0) {		/* last chunk: skip the trailers */
			do {
				if (c_getline(c, line, sizeof line) < 0)
					goto fail;
			} while (line[0]);
			r->done = 1;
			return 0;
		}
	}
	if (!r->eof_body && (size_t)r->left < len)
		len = (size_t)r->left;
	n = c_read(c, buf, len);
	if (n == 0 && r->eof_body) {
		r->done = 1;
		return 0;
	}
	if (n <= 0) {
		seterr(r->cl, "%s: download cut short%s", c->host, NULL);
		goto fail;
	}
	if (!r->eof_body)
		r->left -= n;
	if (r->left == 0 && !r->eof_body) {
		if (r->chunked) {		/* the CR LF after a chunk */
			if (c_getline(c, line, sizeof line) < 0)
				goto fail;
		} else {
			r->done = 1;
		}
	}
	return n;
fail:
	c->dead = 1;
	return -1;
}

void hc_end(hc_resp *r)
{
	hc_conn *c = r->c;
	if (!c)
		return;
	/* finish small leftovers (a redirect's body), so the connection can be used again */
	if (!r->done && !c->dead) {
		if (r->eof_body || (!r->chunked && r->left > 65536)) {
			c->dead = 1;
		} else {
			char buf[1024];
			long total = 0, n;
			while ((n = hc_read(r, buf, sizeof buf)) > 0 && (total += n) < 65536)
				;
			if (!r->done)
				c->dead = 1;
		}
	}
	if (c->dead || r->close) {
		conn_close(r->cl, c);
	} else {
		c->busy = 0;
		c->nreq++;
	}
	r->c = NULL;
}

int hc_request(hc_client *cl, const char *method, const char *url, const char *headers,
	const void *body, size_t blen, int follow, hc_resp *r)
{
	char cur[HC_URLMAX], next[HC_URLMAX], host[256], *path;
	unsigned port;
	int tls, redir, attempt, rc, reused, timedout;
	hc_conn *c;

	memset(r, 0, sizeof *r);
	r->cl = cl;
	r->length = -1;
	path = malloc(HC_URLMAX);
	if (!path) {
		seterr(cl, "out of memory%s%s", NULL, NULL);
		return -1;
	}
	snprintf(cur, sizeof cur, "%s", url);
	for (redir = 0;; redir++) {
		if (parse_url(cur, &tls, host, sizeof host, &port, path, HC_URLMAX) < 0) {
			seterr(cl, "bad URL: %.200s%s", cur, NULL);
			goto fail;
		}
		for (attempt = 0;; attempt++) {
			c = conn_get(cl, tls, host, port, &reused);
			if (!c)
				goto fail;
			r->c = c;
			cl->err[0] = 0;
			rc = send_request(c, method, path, headers, body, blen);
			if (rc < 0) {
				seterr(cl, "%s: sending the request failed%s", host, NULL);
				rc = -2;
			} else {
				rc = read_head(c, r, method);
			}
			if (rc == 0)
				break;
			timedout = c->timedout;
			if (timedout)
				seterr(cl, "%s: timed out%s", host, NULL);
			conn_close(cl, c);
			r->c = NULL;
			/* a kept-alive connection the server had closed: try once more on a new one */
			if (!(rc == -2 && reused && attempt == 0 && !timedout))
				goto fail;
			vlog(cl, 1, "%s: kept connection was closed, reconnecting", host);
		}
		if (follow && redir < 8 && r->location[0] && (r->status == 301 || r->status == 302 || r->status == 303
				|| r->status == 307 || r->status == 308)) {
			resolve_location(cur, r->location, next, sizeof next);
			vlog(cl, 2, "redirect %d to %.120s", r->status, next);
			hc_end(r);
			if (r->status == 303 && strcmp(method, "HEAD") != 0) {
				method = "GET";
				body = NULL;
				blen = 0;
			}
			snprintf(cur, sizeof cur, "%s", next);
			continue;
		}
		break;
	}
	snprintf(r->url, sizeof r->url, "%s", cur);
	free(path);
	return 0;
fail:
	free(path);
	return -1;
}

int hc_get(hc_client *cl, const char *url, hc_resp *r)
{
	return hc_request(cl, "GET", url, NULL, NULL, 0, 1, r);
}
