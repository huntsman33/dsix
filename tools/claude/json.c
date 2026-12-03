/* json.c: see json.h. Licence: GPL-3.0-or-later (this repository). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "json.h"

/* ---- text buffer ---------------------------------------------------------------------------------------------------------- */

void sb_init(sb *b)
{
	memset(b, 0, sizeof *b);
}

void sb_free(sb *b)
{
	free(b->p);
	sb_init(b);
}

void sb_reset(sb *b)
{
	b->len = 0;
	if (b->p)
		b->p[0] = 0;
}

static int sb_room(sb *b, size_t n)
{
	size_t cap;
	char *p;
	if (b->failed)
		return -1;
	if (b->len + n + 1 <= b->cap)
		return 0;
	cap = b->cap ? b->cap : 64;
	while (cap < b->len + n + 1)
		cap = cap < 65536 ? cap * 2 : cap + cap / 2;	/* 16 MB, no MMU: grow gently once it is big */
	p = realloc(b->p, cap);
	if (!p) {
		b->failed = 1;
		return -1;
	}
	b->p = p;
	b->cap = cap;
	return 0;
}

void sb_add(sb *b, const char *s, size_t n)
{
	if (sb_room(b, n) < 0)
		return;
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = 0;
}

void sb_adds(sb *b, const char *s)
{
	sb_add(b, s, strlen(s));
}

void sb_addc(sb *b, char c)
{
	sb_add(b, &c, 1);
}

void sb_addf(sb *b, const char *fmt, ...)
{
	va_list ap;
	int n;
	char small[256];
	va_start(ap, fmt);
	n = vsnprintf(small, sizeof small, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if ((size_t)n < sizeof small) {
		sb_add(b, small, (size_t)n);
		return;
	}
	if (sb_room(b, (size_t)n) < 0)
		return;
	va_start(ap, fmt);
	vsnprintf(b->p + b->len, (size_t)n + 1, fmt, ap);
	va_end(ap);
	b->len += (size_t)n;
}

char *sb_take(sb *b)
{
	char *p = b->p;
	if (!p)
		p = calloc(1, 1);
	sb_init(b);
	return p;
}

/* ---- values --------------------------------------------------------------------------------------------------------------- */

jv *jnew(int type)
{
	jv *v = calloc(1, sizeof *v);
	if (v)
		v->type = type;
	return v;
}

jv *jnew_strn(const char *s, size_t n)
{
	jv *v = jnew(J_STR);
	if (!v)
		return NULL;
	v->s = malloc(n + 1);
	if (!v->s) {
		free(v);
		return NULL;
	}
	memcpy(v->s, s, n);
	v->s[n] = 0;
	v->len = n;
	return v;
}

jv *jnew_str(const char *s)
{
	return jnew_strn(s ? s : "", s ? strlen(s) : 0);
}

jv *jnew_num(long n)
{
	char t[24];
	jv *v = jnew_strn(t, (size_t)sprintf(t, "%ld", n));
	if (v)
		v->type = J_NUM;
	return v;
}

jv *jnew_bool(int b)
{
	return jnew(b ? J_TRUE : J_FALSE);
}

void json_free(jv *v)
{
	while (v) {
		jv *n = v->next;
		json_free(v->child);
		free(v->key);
		free(v->s);
		free(v);
		v = n;
	}
}

static void link_child(jv *parent, jv *v)
{
	v->next = NULL;
	if (parent->last)
		parent->last->next = v;
	else
		parent->child = v;
	parent->last = v;
}

jv *jadd(jv *obj, const char *key, jv *v)
{
	if (!v || !obj)
		return v;
	free(v->key);
	v->key = strdup(key);
	link_child(obj, v);
	return v;
}

jv *jpush(jv *arr, jv *v)
{
	if (v && arr)
		link_child(arr, v);
	return v;
}

void jremove(jv *parent, jv *m)
{
	jv *p, *prev = NULL;
	for (p = parent->child; p; prev = p, p = p->next) {
		if (p != m)
			continue;
		if (prev)
			prev->next = p->next;
		else
			parent->child = p->next;
		if (parent->last == p)
			parent->last = prev;
		p->next = NULL;
		json_free(p);
		return;
	}
}

void jset(jv *obj, const char *key, jv *v)
{
	jv *old = jget(obj, key);
	if (!v)
		return;
	if (old) {	/* replace in place, keeping the order */
		jv tmp = *old;
		json_free(old->child);
		free(old->s);
		old->type = v->type;
		old->s = v->s;
		old->len = v->len;
		old->child = v->child;
		old->last = v->last;
		free(v->key);
		free(v);
		(void)tmp;
		return;
	}
	jadd(obj, key, v);
}

jv *jget(const jv *obj, const char *key)
{
	jv *p;
	if (!obj || obj->type != J_OBJ)
		return NULL;
	for (p = obj->child; p; p = p->next)
		if (p->key && strcmp(p->key, key) == 0)
			return p;
	return NULL;
}

const char *jstr(const jv *obj, const char *key)
{
	jv *v = jget(obj, key);
	return v && v->type == J_STR ? v->s : NULL;
}

long jlong(const jv *obj, const char *key, long def)
{
	jv *v = jget(obj, key);
	return v && v->type == J_NUM ? strtol(v->s, NULL, 10) : def;
}

int jcount(const jv *arr)
{
	int n = 0;
	jv *p;
	if (arr)
		for (p = arr->child; p; p = p->next)
			n++;
	return n;
}

jv *json_clone(const jv *v)
{
	jv *c, *p;
	if (!v)
		return NULL;
	c = jnew(v->type);
	if (!c)
		return NULL;
	if (v->s) {
		c->s = malloc(v->len + 1);
		if (!c->s) {
			free(c);
			return NULL;
		}
		memcpy(c->s, v->s, v->len + 1);
		c->len = v->len;
	}
	if (v->key)
		c->key = strdup(v->key);
	for (p = v->child; p; p = p->next) {
		jv *k = json_clone(p);
		if (!k) {
			json_free(c);
			return NULL;
		}
		link_child(c, k);
	}
	return c;
}

/* ---- parser --------------------------------------------------------------------------------------------------------------- */

typedef struct {
	const char *p, *end;
	const char *err;
	int depth;
} ps;

static void ws(ps *s)
{
	while (s->p < s->end && (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r'))
		s->p++;
}

static int hex4(const char *p, unsigned *out)
{
	unsigned v = 0;
	int i;
	for (i = 0; i < 4; i++) {
		char c = p[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= (unsigned)(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= (unsigned)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= (unsigned)(c - 'A' + 10);
		else
			return -1;
	}
	*out = v;
	return 0;
}

static void put_utf8(sb *b, unsigned c)
{
	char t[4];
	if (c < 0x80) {
		t[0] = (char)c;
		sb_add(b, t, 1);
	} else if (c < 0x800) {
		t[0] = (char)(0xc0 | (c >> 6));
		t[1] = (char)(0x80 | (c & 0x3f));
		sb_add(b, t, 2);
	} else if (c < 0x10000) {
		t[0] = (char)(0xe0 | (c >> 12));
		t[1] = (char)(0x80 | ((c >> 6) & 0x3f));
		t[2] = (char)(0x80 | (c & 0x3f));
		sb_add(b, t, 3);
	} else {
		t[0] = (char)(0xf0 | (c >> 18));
		t[1] = (char)(0x80 | ((c >> 12) & 0x3f));
		t[2] = (char)(0x80 | ((c >> 6) & 0x3f));
		t[3] = (char)(0x80 | (c & 0x3f));
		sb_add(b, t, 4);
	}
}

/* a string at s->p (after the opening quote) into b */
static int parse_string(ps *s, sb *b)
{
	while (s->p < s->end) {
		const char *run = s->p;
		while (s->p < s->end && *s->p != '"' && *s->p != '\\' && (unsigned char)*s->p >= 0x20)
			s->p++;
		sb_add(b, run, (size_t)(s->p - run));
		if (s->p >= s->end)
			break;
		if (*s->p == '"') {
			s->p++;
			return b->failed ? -1 : 0;
		}
		if ((unsigned char)*s->p < 0x20) {
			s->err = "control character in a string";
			return -1;
		}
		s->p++;	/* backslash */
		if (s->p >= s->end)
			break;
		switch (*s->p++) {
		case '"': sb_addc(b, '"'); break;
		case '\\': sb_addc(b, '\\'); break;
		case '/': sb_addc(b, '/'); break;
		case 'b': sb_addc(b, '\b'); break;
		case 'f': sb_addc(b, '\f'); break;
		case 'n': sb_addc(b, '\n'); break;
		case 'r': sb_addc(b, '\r'); break;
		case 't': sb_addc(b, '\t'); break;
		case 'u': {
			unsigned c, lo;
			if (s->end - s->p < 4 || hex4(s->p, &c) < 0) {
				s->err = "bad \\u escape";
				return -1;
			}
			s->p += 4;
			if (c >= 0xd800 && c < 0xdc00 && s->end - s->p >= 6 && s->p[0] == '\\' && s->p[1] == 'u'
					&& hex4(s->p + 2, &lo) == 0 && lo >= 0xdc00 && lo < 0xe000) {
				c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
				s->p += 6;
			} else if (c >= 0xd800 && c < 0xe000) {
				c = 0xfffd;
			}
			put_utf8(b, c);
			break;
		}
		default:
			s->err = "bad escape";
			return -1;
		}
	}
	s->err = "unterminated string";
	return -1;
}

static jv *parse_value(ps *s);

static jv *parse_container(ps *s, int type)
{
	jv *v = jnew(type);
	char close = type == J_OBJ ? '}' : ']';
	if (!v) {
		s->err = "out of memory";
		return NULL;
	}
	if (++s->depth > 64) {
		s->err = "nested too deeply";
		goto fail;
	}
	s->p++;
	ws(s);
	if (s->p < s->end && *s->p == close) {
		s->p++;
		s->depth--;
		return v;
	}
	for (;;) {
		jv *m;
		char *key = NULL;
		ws(s);
		if (type == J_OBJ) {
			sb k;
			if (s->p >= s->end || *s->p != '"') {
				s->err = "expected a member name";
				goto fail;
			}
			s->p++;
			sb_init(&k);
			if (parse_string(s, &k) < 0) {
				sb_free(&k);
				goto fail;
			}
			key = sb_take(&k);
			ws(s);
			if (s->p >= s->end || *s->p != ':') {
				free(key);
				s->err = "expected ':'";
				goto fail;
			}
			s->p++;
		}
		m = parse_value(s);
		if (!m) {
			free(key);
			goto fail;
		}
		m->key = key;
		link_child(v, m);
		ws(s);
		if (s->p < s->end && *s->p == ',') {
			s->p++;
			continue;
		}
		if (s->p < s->end && *s->p == close) {
			s->p++;
			s->depth--;
			return v;
		}
		s->err = type == J_OBJ ? "expected ',' or '}'" : "expected ',' or ']'";
		goto fail;
	}
fail:
	json_free(v);
	return NULL;
}

static jv *parse_value(ps *s)
{
	ws(s);
	if (s->p >= s->end) {
		s->err = "unexpected end";
		return NULL;
	}
	switch (*s->p) {
	case '{':
		return parse_container(s, J_OBJ);
	case '[':
		return parse_container(s, J_ARR);
	case '"': {
		sb b;
		jv *v;
		s->p++;
		sb_init(&b);
		if (parse_string(s, &b) < 0) {
			sb_free(&b);
			return NULL;
		}
		v = jnew(J_STR);
		if (!v) {
			sb_free(&b);
			s->err = "out of memory";
			return NULL;
		}
		v->len = b.len;
		v->s = sb_take(&b);
		return v;
	}
	case 't':
		if (s->end - s->p >= 4 && memcmp(s->p, "true", 4) == 0) {
			s->p += 4;
			return jnew(J_TRUE);
		}
		break;
	case 'f':
		if (s->end - s->p >= 5 && memcmp(s->p, "false", 5) == 0) {
			s->p += 5;
			return jnew(J_FALSE);
		}
		break;
	case 'n':
		if (s->end - s->p >= 4 && memcmp(s->p, "null", 4) == 0) {
			s->p += 4;
			return jnew(J_NULL);
		}
		break;
	default: {
		const char *st = s->p;
		jv *v;
		if (*s->p == '-')
			s->p++;
		while (s->p < s->end && ((*s->p >= '0' && *s->p <= '9') || *s->p == '.' || *s->p == 'e' || *s->p == 'E'
				|| *s->p == '+' || *s->p == '-'))
			s->p++;
		if (s->p == st || (s->p == st + 1 && *st == '-'))
			break;
		v = jnew_strn(st, (size_t)(s->p - st));
		if (v)
			v->type = J_NUM;
		return v;
	}
	}
	s->err = "unexpected character";
	return NULL;
}

jv *json_parse(const char *text, size_t len, const char **err)
{
	ps s;
	jv *v;
	s.p = text;
	s.end = text + len;
	s.err = NULL;
	s.depth = 0;
	v = parse_value(&s);
	if (v) {
		ws(&s);
		if (s.p != s.end) {
			json_free(v);
			v = NULL;
			s.err = "text after the value";
		}
	}
	if (!v && err)
		*err = s.err ? s.err : "out of memory";
	return v;
}

/* ---- writer --------------------------------------------------------------------------------------------------------------- */

static void write_string(sb *b, const char *s, size_t n)
{
	static const char hex[] = "0123456789abcdef";
	size_t i, run = 0;
	sb_addc(b, '"');
	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		const char *e = NULL;
		char u[6];
		if (c >= 0x20 && c != '"' && c != '\\')
			continue;
		sb_add(b, s + run, i - run);
		run = i + 1;
		switch (c) {
		case '"': e = "\\\""; break;
		case '\\': e = "\\\\"; break;
		case '\n': e = "\\n"; break;
		case '\r': e = "\\r"; break;
		case '\t': e = "\\t"; break;
		case '\b': e = "\\b"; break;
		case '\f': e = "\\f"; break;
		}
		if (e) {
			sb_adds(b, e);
		} else {
			u[0] = '\\'; u[1] = 'u'; u[2] = '0'; u[3] = '0';
			u[4] = hex[c >> 4]; u[5] = hex[c & 15];
			sb_add(b, u, 6);
		}
	}
	sb_add(b, s + run, n - run);
	sb_addc(b, '"');
}

void json_write(sb *b, const jv *v)
{
	jv *p;
	if (!v) {
		sb_adds(b, "null");
		return;
	}
	switch (v->type) {
	case J_NULL: sb_adds(b, "null"); break;
	case J_TRUE: sb_adds(b, "true"); break;
	case J_FALSE: sb_adds(b, "false"); break;
	case J_NUM: sb_add(b, v->s, v->len); break;
	case J_STR: write_string(b, v->s, v->len); break;
	case J_ARR:
	case J_OBJ:
		sb_addc(b, v->type == J_OBJ ? '{' : '[');
		for (p = v->child; p; p = p->next) {
			if (p != v->child)
				sb_addc(b, ',');
			if (v->type == J_OBJ) {
				write_string(b, p->key ? p->key : "", p->key ? strlen(p->key) : 0);
				sb_addc(b, ':');
			}
			json_write(b, p);
		}
		sb_addc(b, v->type == J_OBJ ? '}' : ']');
		break;
	}
}
