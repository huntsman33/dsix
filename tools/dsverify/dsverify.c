/* dsverify: checks an Ed25519 signature (RFC 8032) for dspkg, the DSi package manager (docs/DSPKG.md).
 *
 *   dsverify KEYFILE SIGFILE FILE    exit 0 if SIGFILE is KEYFILE's signature of FILE, 1 if not, 2 on errors
 *   dsverify -t                      self-test with RFC 8032 test vectors, and how long one check takes
 *
 * KEYFILE holds the public key as 64 hex digits, SIGFILE the signature as 128 hex digits (whitespace and lines starting with '#'
 * are ignored). The curve arithmetic is Monocypher 4.0.3 (monocypher.c, CC0 / BSD-2); Ed25519 needs SHA-512, which is below.
 * The host signs with OpenSSL (scripts/dspkg-sign.sh), so no secret key ever reaches the DSi.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/time.h>
#include "monocypher.h"

/* ---- SHA-512 (FIPS 180-4) ---- */
typedef struct { uint64_t h[8]; uint8_t buf[128]; uint64_t len; unsigned n; } sha512_ctx;

static const uint64_t K[80] = {
	0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
	0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
	0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
	0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
	0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
	0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
	0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
	0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
	0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
	0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
	0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
	0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
	0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
	0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
	0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
	0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL };

#define ROR(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static void sha512_block(sha512_ctx *c, const uint8_t *p)
{
	uint64_t w[80], a, b, d, e, f, g, h, cc, t1, t2;
	int i;
	for (i = 0; i < 16; i++) {
		w[i] = 0;
		int j;
		for (j = 0; j < 8; j++) w[i] = (w[i] << 8) | p[i * 8 + j];
	}
	for (i = 16; i < 80; i++) {
		uint64_t s0 = ROR(w[i - 15], 1) ^ ROR(w[i - 15], 8) ^ (w[i - 15] >> 7);
		uint64_t s1 = ROR(w[i - 2], 19) ^ ROR(w[i - 2], 61) ^ (w[i - 2] >> 6);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3]; e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
	for (i = 0; i < 80; i++) {
		t1 = h + (ROR(e, 14) ^ ROR(e, 18) ^ ROR(e, 41)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
		t2 = (ROR(a, 28) ^ ROR(a, 34) ^ ROR(a, 39)) + ((a & b) ^ (a & cc) ^ (b & cc));
		h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
	}
	c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha512_init(sha512_ctx *c)
{
	static const uint64_t iv[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
		0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
	memcpy(c->h, iv, sizeof iv);
	c->len = 0; c->n = 0;
}

static void sha512_update(sha512_ctx *c, const uint8_t *p, size_t n)
{
	c->len += n;
	while (n > 0) {
		size_t k = 128 - c->n;
		if (k > n) k = n;
		memcpy(c->buf + c->n, p, k);
		c->n += k; p += k; n -= k;
		if (c->n == 128) { sha512_block(c, c->buf); c->n = 0; }
	}
}

static void sha512_final(sha512_ctx *c, uint8_t out[64])
{
	uint64_t bits = c->len * 8;
	int i;
	c->buf[c->n++] = 0x80;
	if (c->n > 112) { memset(c->buf + c->n, 0, 128 - c->n); sha512_block(c, c->buf); c->n = 0; }
	memset(c->buf + c->n, 0, 120 - c->n);
	for (i = 0; i < 8; i++) c->buf[120 + i] = (uint8_t)(bits >> (56 - 8 * i));
	sha512_block(c, c->buf);
	for (i = 0; i < 64; i++) out[i] = (uint8_t)(c->h[i / 8] >> (56 - 8 * (i % 8)));
}

/* ---- Ed25519 verify: S*B == R + H(R || A || M)*A ---- */
static int ed25519_check(const uint8_t sig[64], const uint8_t pub[32], const uint8_t *msg, size_t n)
{
	sha512_ctx c;
	uint8_t h[64], r[32];
	sha512_init(&c);
	sha512_update(&c, sig, 32);
	sha512_update(&c, pub, 32);
	sha512_update(&c, msg, n);
	sha512_final(&c, h);
	crypto_eddsa_reduce(r, h);
	return crypto_eddsa_check_equation(sig, pub, r);	/* 0: valid */
}

/* ---- files ---- */
static int hexval(int ch)
{
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

/* n bytes from a hex string; whitespace and '#' comment lines ignored. Returns 0 on success. */
static int parse_hex(const char *s, uint8_t *out, size_t n)
{
	size_t got = 0;
	int hi = -1, comment = 0;
	for (; *s; s++) {
		int v;
		if (comment) { if (*s == '\n') comment = 0; continue; }
		if (*s == '#') { comment = 1; continue; }
		if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') continue;
		v = hexval((unsigned char)*s);
		if (v < 0 || got >= n) return -1;
		if (hi < 0) hi = v; else { out[got++] = (uint8_t)(hi << 4 | v); hi = -1; }
	}
	return got == n && hi < 0 ? 0 : -1;
}

static uint8_t *read_file(const char *name, size_t *len)
{
	FILE *f = fopen(name, "rb");
	uint8_t *p = NULL;
	size_t cap = 0, n = 0;
	if (!f) return NULL;
	for (;;) {
		if (n == cap) {
			uint8_t *q;
			cap = cap ? cap * 2 : 4096;
			q = realloc(p, cap + 1);
			if (!q) { free(p); fclose(f); return NULL; }
			p = q;
		}
		size_t k = fread(p + n, 1, cap - n, f);
		if (k == 0) break;
		n += k;
	}
	fclose(f);
	p[n] = 0;
	*len = n;
	return p;
}

static int read_hex_file(const char *name, uint8_t *out, size_t n)
{
	size_t len;
	uint8_t *p = read_file(name, &len);
	int r;
	if (!p) { fprintf(stderr, "dsverify: can't read %s\n", name); return -1; }
	r = parse_hex((const char *)p, out, n);
	free(p);
	if (r) fprintf(stderr, "dsverify: %s: expected %u hex bytes\n", name, (unsigned)n);
	return r;
}

/* ---- self-test: RFC 8032 section 7.1, tests 1 and 2 ---- */
static int selftest(void)
{
	static const char *vec[2][3] = {
		{ "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
		  "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b" },
		{ "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
		  "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00" } };
	uint8_t pub[32], sig[64], msg[1];
	struct timeval t0, t1;
	long ms;
	int i, bad = 0;
	sha512_ctx c;
	uint8_t h[64];
	/* SHA-512("abc") */
	static const char abc[] = "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f";
	uint8_t want[64];
	sha512_init(&c); sha512_update(&c, (const uint8_t *)"abc", 3); sha512_final(&c, h);
	parse_hex(abc, want, 64);
	if (memcmp(h, want, 64)) { printf("SHA-512: FAIL\n"); bad++; } else printf("SHA-512: ok\n");
	for (i = 0; i < 2; i++) {
		size_t n = strlen(vec[i][1]) / 2;
		parse_hex(vec[i][0], pub, 32);
		if (n) parse_hex(vec[i][1], msg, n);
		parse_hex(vec[i][2], sig, 64);
		gettimeofday(&t0, NULL);
		int good = ed25519_check(sig, pub, msg, n) == 0;
		gettimeofday(&t1, NULL);
		sig[10] ^= 1;
		int forged = ed25519_check(sig, pub, msg, n) == 0;
		ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_usec - t0.tv_usec) / 1000;
		printf("RFC 8032 test %d: %s, tampered signature %s (%ld ms per check)\n", i + 1, good ? "ok" : "FAIL",
		       forged ? "ACCEPTED (FAIL)" : "rejected (ok)", ms);
		if (!good || forged) bad++;
	}
	printf(bad ? "self-test FAILED\n" : "self-test passed\n");
	return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
	uint8_t pub[32], sig[64], *msg;
	size_t len;
	int r;
	if (argc == 2 && !strcmp(argv[1], "-t")) return selftest();
	if (argc != 4) {
		fprintf(stderr, "usage: dsverify KEYFILE SIGFILE FILE   (exit 0 if the Ed25519 signature is good)\n       dsverify -t\n");
		return 2;
	}
	if (read_hex_file(argv[1], pub, 32) || read_hex_file(argv[2], sig, 64)) return 2;
	msg = read_file(argv[3], &len);
	if (!msg) { fprintf(stderr, "dsverify: can't read %s\n", argv[3]); return 2; }
	r = ed25519_check(sig, pub, msg, len);
	free(msg);
	if (r) { fprintf(stderr, "dsverify: BAD signature on %s\n", argv[3]); return 1; }
	return 0;
}
