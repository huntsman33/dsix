/*
 * json.h: a small JSON tree (parse, build, write) for the Claude CLI on the DSi (docs/CLAUDE-CLI.md).
 * No floating point (the DSi has no FPU): numbers are kept as their text. Strings are UTF-8 with a length (they may hold NUL).
 * Licence: GPL-3.0-or-later (this repository).
 */
#ifndef CJSON_H
#define CJSON_H

#include <stddef.h>

enum { J_NULL, J_FALSE, J_TRUE, J_NUM, J_STR, J_ARR, J_OBJ };

typedef struct jv jv;
struct jv {
	int type;
	char *key;		/* the member name, when this value is inside an object */
	char *s;		/* J_STR: the string (NUL-terminated too); J_NUM: the number's text */
	size_t len;		/* length of s */
	jv *child, *last;	/* J_ARR / J_OBJ members */
	jv *next;
};

/* a growing text buffer */
typedef struct {
	char *p;
	size_t len, cap;
	int failed;		/* out of memory once: everything after is dropped */
} sb;

void sb_init(sb *b);
void sb_free(sb *b);
void sb_add(sb *b, const char *s, size_t n);
void sb_adds(sb *b, const char *s);
void sb_addc(sb *b, char c);
void sb_addf(sb *b, const char *fmt, ...);
void sb_reset(sb *b);
char *sb_take(sb *b);	/* the text (NUL-terminated), the buffer is left empty; caller frees */

jv *json_parse(const char *s, size_t len, const char **err);
void json_write(sb *b, const jv *v);	/* compact */
void json_free(jv *v);
jv *json_clone(const jv *v);

jv *jnew(int type);
jv *jnew_str(const char *s);
jv *jnew_strn(const char *s, size_t n);
jv *jnew_num(long n);
jv *jnew_bool(int b);
jv *jadd(jv *obj, const char *key, jv *v);	/* returns v (NULL v: nothing added) */
jv *jpush(jv *arr, jv *v);
void jset(jv *obj, const char *key, jv *v);	/* replace or add */
void jremove(jv *parent, jv *member);		/* unlink and free */

jv *jget(const jv *obj, const char *key);
const char *jstr(const jv *obj, const char *key);	/* the string, or NULL */
long jlong(const jv *obj, const char *key, long def);
int jcount(const jv *arr);

#endif
