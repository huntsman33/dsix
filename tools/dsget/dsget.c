/*
 * dsget: an HTTPS downloader for the DSi, on BearSSL (docs/DSGET.md).
 * Several URLs in one run share connections (keep-alive) and TLS sessions; -s keeps the sessions for the next run.
 * Certificates are checked against /usr/share/dsget/roots.pem (or -C FILE).
 * Licence: GPL-3.0-or-later (this repository). BearSSL (bearssl/) is MIT.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "https.h"

#define VERSION "1"
#define DEFAULT_ROOTS "/usr/share/dsget/roots.pem"

static void usage(void)
{
	fputs("dsget " VERSION ": HTTPS downloads for the DSi (BearSSL, TLS 1.2, certificates checked)\n"
		"usage: dsget [options] [-o FILE] URL [[-o FILE] URL]...\n"
		"  -o FILE   save the next URL as FILE (- = standard output); default: the URL's last part\n"
		"  -q        quiet: no line per file\n"
		"  -v        connections, handshakes and timings (-v -v: HTTP headers too)\n"
		"  -C FILE   trusted root certificates, PEM (default $DSGET_ROOTS, or " DEFAULT_ROOTS ")\n"
		"  -s FILE   keep TLS sessions and checked server certificates in FILE for the next run (it holds secrets)\n"
		"  -K        check every certificate chain in full, even for a server certificate already checked\n"
		"  -T SECS   timeout for connecting and for each read (default 30)\n"
		"  -U AGENT  User-Agent (default dsget/" VERSION ")\n"
		"  -b        benchmark the ciphers and key exchanges on this CPU\n"
		"URLs in one run share connections. https_proxy=http://HOST:PORT tunnels through a proxy (for PC tests).\n",
		stderr);
}

static const char *secs(long ms, char *buf)
{
	if (ms < 0)
		ms = 0;
	sprintf(buf, "%ld.%ld", ms / 1000, (ms % 1000) / 100);
	return buf;
}

/* the last part of a URL's path, without the query */
static void url_base(const char *url, char *out, size_t max)
{
	const char *p = strstr(url, "://"), *e, *s;
	p = p ? p + 3 : url;
	e = p + strcspn(p, "?#");
	s = e;
	while (s > p && s[-1] != '/')
		s--;
	if (s == p || s == e)
		snprintf(out, max, "index.html");
	else
		snprintf(out, max, "%.*s", (int)(e - s), s);
}

static int write_all(int fd, const unsigned char *p, long n)
{
	while (n > 0) {
		ssize_t w = write(fd, p, (size_t)n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		p += w;
		n -= w;
	}
	return 0;
}

static int fetch_one(hc_client *cl, const char *url, const char *out, int quiet, unsigned char *buf, size_t bufsize)
{
	hc_resp r;
	char part[1024], name[256], b[24];
	int fd, tostdout = strcmp(out, "-") == 0;
	long total = 0, n, t0 = hc_ms(), ms, synced = 0;

	url_base(url, name, sizeof name);
	if (hc_get(cl, url, &r) < 0) {
		fprintf(stderr, "dsget: %s\n", cl->err);
		return -1;
	}
	if (r.status != 200) {
		fprintf(stderr, "dsget: %s: HTTP %d\n", name, r.status);
		hc_end(&r);
		return -1;
	}
	if (tostdout) {
		fd = 1;
	} else {
		snprintf(part, sizeof part, "%s.part", out);
		fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd < 0) {
			fprintf(stderr, "dsget: can't write %s: %s\n", part, strerror(errno));
			hc_end(&r);
			return -1;
		}
	}
	while ((n = hc_read(&r, buf, bufsize)) > 0) {
		if (write_all(fd, buf, n) < 0) {
			fprintf(stderr, "dsget: writing %s: %s\n", out, strerror(errno));
			n = -2;
			break;
		}
		total += n;
		/* 13 MB of RAM and no swap: don't let megabytes of unwritten file data pile up */
		if (!tostdout && total - synced >= 1024L * 1024) {
			fsync(fd);
			synced = total;
		}
	}
	if (n == -1)
		fprintf(stderr, "dsget: %s: %s\n", name, cl->err);
	if (n == 0 && r.length >= 0 && total != r.length) {
		fprintf(stderr, "dsget: %s: got %ld of %ld bytes\n", name, total, r.length);
		n = -1;
	}
	hc_end(&r);
	if (!tostdout) {
		if (close(fd) < 0 && n == 0)
			n = -2;
		if (n != 0) {
			unlink(part);
			return -1;
		}
		if (rename(part, out) < 0) {
			fprintf(stderr, "dsget: can't rename %s: %s\n", part, strerror(errno));
			unlink(part);
			return -1;
		}
	} else if (n != 0) {
		return -1;
	}
	ms = hc_ms() - t0;
	if (!quiet)
		fprintf(tostdout ? stderr : stdout, "  %s: %ld bytes in %s s (%ld KB/s)\n", name, total, secs(ms, b),
			ms > 0 ? (long)((long long)total * 1000 / 1024 / ms) : 0L);
	fflush(stdout);
	return 0;
}

/* ---- -b: how fast is this CPU at the TLS pieces? ------------------------------------------------------------------------ */

static void bench_cipher(const char *name, int which, unsigned char *buf, size_t len)
{
	unsigned char key[32], iv[16], tag[16];
	long t0 = hc_ms(), ms, bytes = 0;
	br_aes_ct_ctr_keys aes;
	br_poly1305_run poly = br_poly1305_ctmul32_run;
	char b[16];

	memset(key, 7, sizeof key);
	memset(iv, 3, sizeof iv);
	br_aes_ct_ctr_init(&aes, key, 16);
	do {
		switch (which) {
		case 0: br_chacha20_ct_run(key, iv, 0, buf, len); break;
		case 1: poly(key, iv, buf, len, NULL, 0, tag, br_chacha20_ct_run, 1); break;
		case 2: br_aes_ct_ctr_run(&aes, iv, 0, buf, len); break;
		case 3: br_ghash_ctmul32(tag, key, buf, len); break;
		case 4: { br_sha256_context h; br_sha256_init(&h); br_sha256_update(&h, buf, len); br_sha256_out(&h, tag); } break;
		}
		bytes += (long)len;
		ms = hc_ms() - t0;
	} while (ms < 1000);
	printf("  %-24s %6ld KB/s\n", name, (long)((long long)bytes * 1000 / 1024 / ms));
	(void)b;
}

static void bench_op(const char *name, int which)
{
	unsigned char k[32], pt[133], n[256], x[256];
	br_rsa_public_key pk;
	static const unsigned char e[3] = { 1, 0, 1 };
	long t0 = hc_ms(), ms;
	int ops = 0;
	size_t len;
	char b[16];

	memset(k, 0x5a, sizeof k);
	memset(n, 0xc3, sizeof n);
	n[255] |= 1;
	memset(x, 0x42, sizeof x);
	do {
		switch (which) {
		case 0:			/* X25519: one scalar multiplication */
			memset(pt, 0, 32);
			pt[0] = 9;
			br_ec_all_m31.mul(pt, 32, k, 32, BR_EC_curve25519);
			break;
		case 1:			/* P-256: one key pair (ECDHE needs two multiplications in all) */
			len = br_ec_all_m31.mulgen(pt, k, 32, BR_EC_secp256r1);
			(void)len;
			break;
		case 2:			/* RSA-2048 public key operation (checking a signature) */
			pk.n = n;
			pk.nlen = 256;
			pk.e = (unsigned char *)e;
			pk.elen = 3;
			memset(x, 0x42, sizeof x);
			br_rsa_i31_public(x, 256, &pk);
			break;
		case 3:			/* P-384 multiplication (half of an ECDSA P-384 check) */
			len = br_ec_all_m31.mulgen(pt, k, 32, BR_EC_secp384r1);
			(void)len;
			break;
		}
		ops++;
		ms = hc_ms() - t0;
	} while (ms < 1000);
	ms = ms * 10 / ops;	/* tenths of a millisecond */
	printf("  %-24s %4ld.%ld ms each\n", name, ms / 10, ms % 10);
	(void)b;
}

static int bench(void)
{
	unsigned char *buf = malloc(16384);
	if (!buf)
		return 1;
	memset(buf, 0x11, 16384);
	puts("dsget -b: one second of each");
	bench_cipher("ChaCha20", 0, buf, 16384);
	bench_cipher("Poly1305", 1, buf, 16384);
	bench_cipher("AES-128-CTR (ct)", 2, buf, 16384);
	bench_cipher("GHASH (ctmul32)", 3, buf, 16384);
	bench_cipher("SHA-256", 4, buf, 16384);
	bench_op("X25519", 0);
	bench_op("P-256 key pair", 1);
	bench_op("P-384 multiply", 3);
	bench_op("RSA-2048 verify", 2);
	free(buf);
	return 0;
}

/* ---- main ----------------------------------------------------------------------------------------------------------------- */

static void set_proxy(hc_client *cl, char *hostbuf, size_t max)
{
	const char *p = getenv("https_proxy");
	char *c;
	if (!p || !*p)
		p = getenv("HTTPS_PROXY");
	if (!p || !*p)
		return;
	if (strncmp(p, "http://", 7) == 0)
		p += 7;
	if (strchr(p, '@'))
		p = strchr(p, '@') + 1;
	snprintf(hostbuf, max, "%s", p);
	hostbuf[strcspn(hostbuf, "/")] = 0;
	c = strrchr(hostbuf, ':');
	cl->proxy_port = 3128;
	if (c) {
		*c = 0;
		cl->proxy_port = (unsigned)atoi(c + 1);
	}
	cl->proxy_host = hostbuf;
}

int main(int argc, char **argv)
{
	static hc_client cl;
	const char *roots = DEFAULT_ROOTS, *sessfile = NULL, *out = NULL;
	char proxy[256], name[256], b1[16], b2[16];
	int i, quiet = 0, failed = 0, nurl = 0, loaded = 0;
	unsigned char *buf;
	const size_t bufsize = 16384;
	long t0 = hc_ms();

	hc_init(&cl);
	set_proxy(&cl, proxy, sizeof proxy);
	if (getenv("DSGET_ROOTS") && *getenv("DSGET_ROOTS"))
		roots = getenv("DSGET_ROOTS");
	buf = malloc(bufsize);
	if (!buf) {
		fputs("dsget: out of memory\n", stderr);
		return 1;
	}
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] == '-' && a[1] && a[2] == 0 && strchr("oCsTU", a[1])) {
			if (i + 1 >= argc) {
				usage();
				return 2;
			}
			switch (a[1]) {
			case 'o': out = argv[++i]; break;
			case 'C': roots = argv[++i]; break;
			case 's': sessfile = argv[++i]; break;
			case 'T': cl.timeout_ms = atoi(argv[++i]) * 1000; break;
			case 'U': cl.user_agent = argv[++i]; break;
			}
			continue;
		}
		if (strcmp(a, "-q") == 0) { quiet = 1; continue; }
		if (strcmp(a, "-K") == 0) { cl.no_known = 1; continue; }
		if (strcmp(a, "-v") == 0) { cl.verbose++; continue; }
		if (strcmp(a, "-vv") == 0) { cl.verbose += 2; continue; }
		if (strcmp(a, "-b") == 0) return bench();
		if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0 || a[0] == '-') {
			usage();
			return a[1] == 'h' || a[1] == '-' ? 0 : 2;
		}
		/* a URL */
		nurl++;
		if (!loaded) {
			cl.roots_file = roots;	/* read only if a certificate chain has to be checked */
			if (sessfile) {
				int ns = hc_sessions_load(&cl, sessfile);
				if (cl.verbose && ns)
					fprintf(stderr, "  %d saved TLS session(s) and certificate(s) from %s\n", ns, sessfile);
			}
			loaded = 1;
		}
		if (!out) {
			url_base(a, name, sizeof name);
			out = name;
		}
		if (fetch_one(&cl, a, out, quiet, buf, bufsize) < 0) {
			failed = 1;
			break;
		}
		out = NULL;
	}
	if (nurl == 0) {
		usage();
		return 2;
	}
	if (sessfile && loaded && hc_sessions_save(&cl, sessfile) < 0 && cl.verbose)
		fprintf(stderr, "dsget: can't save sessions to %s\n", sessfile);
	if (cl.verbose)
		fprintf(stderr, "  %d connection(s), %d reused; %d TLS handshake(s) (%d resumed, %d known certificate) in %s s; total %s s\n",
			cl.n_connect, cl.n_reused, cl.n_handshake, cl.n_resumed, cl.n_known_hits, secs(cl.ms_handshake, b1),
			secs(hc_ms() - t0, b2));
	hc_free(&cl);
	free(buf);
	return failed;
}
