/*
 * The smallest JSON the relay protocol needs: integers, strings, booleans, objects and arrays. No floats, no escapes beyond \" and \\.
 *
 * Writer: keys must be written in sorted order (the canonical text of the protocol: sorted keys, no spaces). The writer checks it, so a
 * message written in the wrong order is an error in a test, not a quiet mismatch with the server.
 * Reader: a flat token list (like jsmn) and lookups by key. Unknown keys are skipped.
 */
#ifndef MF_JSON_H
#define MF_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MF_JW_DEPTH 6
#define MF_JW_KEY 32

typedef struct {
    char *buf;
    size_t cap, len;
    bool err;
    int depth;
    bool first[MF_JW_DEPTH + 1];           /* nothing written yet at this depth */
    bool is_obj[MF_JW_DEPTH + 1];
    char last_key[MF_JW_DEPTH + 1][MF_JW_KEY];
} mf_jw_t;

void mf_jw_init(mf_jw_t *w, char *buf, size_t cap);
void mf_jw_obj(mf_jw_t *w);                 /* start an object (a value, or an array element) */
void mf_jw_end_obj(mf_jw_t *w);
void mf_jw_arr(mf_jw_t *w);
void mf_jw_end_arr(mf_jw_t *w);
void mf_jw_key(mf_jw_t *w, const char *key);  /* inside an object, before its value */
void mf_jw_u64(mf_jw_t *w, uint64_t v);
void mf_jw_i64(mf_jw_t *w, int64_t v);
void mf_jw_bool(mf_jw_t *w, bool v);
void mf_jw_str(mf_jw_t *w, const char *s);
/* Returns the length (without the terminator), or -1 if anything overflowed or was out of order. The text is always terminated. */
int mf_jw_done(mf_jw_t *w);

typedef enum { MF_J_NONE = 0, MF_J_OBJ, MF_J_ARR, MF_J_STR, MF_J_INT, MF_J_BOOL } mf_jtype_t;

typedef struct {
    uint8_t type;
    int start, end;                         /* of the value text; strings without their quotes */
    int size;                               /* members of an object, elements of an array */
    int next;                               /* index of the first token after this value and everything inside it */
} mf_jtok_t;

typedef struct {
    const char *js;
    mf_jtok_t *tok;
    int n, cap;
} mf_jdoc_t;

/* Parse `len` bytes. Returns the token count or a negative value for malformed or oversized input. Token 0 is the root. */
int mf_json_parse(mf_jdoc_t *d, const char *js, size_t len, mf_jtok_t *tok, int cap);
/* Token of `key` in the object at `obj`, or -1. */
int mf_json_get(const mf_jdoc_t *d, int obj, const char *key);
/* First element of the array at `arr` (then follow `next`), or -1 if it is empty. */
int mf_json_first(const mf_jdoc_t *d, int arr);
bool mf_json_int(const mf_jdoc_t *d, int t, int64_t *out);
bool mf_json_bool(const mf_jdoc_t *d, int t, bool *out);
/* Copy a string value into out; false if it is not a string or does not fit. */
bool mf_json_str(const mf_jdoc_t *d, int t, char *out, size_t cap);
bool mf_json_streq(const mf_jdoc_t *d, int t, const char *s);

#endif
