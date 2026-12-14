#include "mf_json.h"

#include <string.h>

/* ---------------------------------------------------------------- writer */

static void put(mf_jw_t *w, const char *s, size_t n)
{
    if (w->len + n + 1 > w->cap) {
        w->err = true;
        return;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
    w->buf[w->len] = 0;
}

static void putc_(mf_jw_t *w, char c)
{
    put(w, &c, 1);
}

void mf_jw_init(mf_jw_t *w, char *buf, size_t cap)
{
    memset(w, 0, sizeof(*w));
    w->buf = buf;
    w->cap = cap;
    w->first[0] = true;
    if (cap) {
        buf[0] = 0;
    }
}

/* Before any value: a comma if this is not the first thing at this depth (an object value comes after its key, which wrote the comma). */
static void before_value(mf_jw_t *w)
{
    if (w->is_obj[w->depth]) {
        return;                                 /* the key did it */
    }
    if (!w->first[w->depth]) {
        putc_(w, ',');
    }
    w->first[w->depth] = false;
}

static void open(mf_jw_t *w, char c, bool obj)
{
    before_value(w);
    if (w->depth >= MF_JW_DEPTH) {
        w->err = true;
        return;
    }
    putc_(w, c);
    w->depth++;
    w->first[w->depth] = true;
    w->is_obj[w->depth] = obj;
    w->last_key[w->depth][0] = 0;
}

static void close_(mf_jw_t *w, char c)
{
    if (w->depth == 0) {
        w->err = true;
        return;
    }
    putc_(w, c);
    w->depth--;
}

void mf_jw_obj(mf_jw_t *w) { open(w, '{', true); }
void mf_jw_end_obj(mf_jw_t *w) { close_(w, '}'); }
void mf_jw_arr(mf_jw_t *w) { open(w, '[', false); }
void mf_jw_end_arr(mf_jw_t *w) { close_(w, ']'); }

void mf_jw_key(mf_jw_t *w, const char *key)
{
    if (!w->is_obj[w->depth] || w->depth == 0 || strlen(key) >= MF_JW_KEY) {
        w->err = true;
        return;
    }
    if (strcmp(key, w->last_key[w->depth]) <= 0 && w->last_key[w->depth][0]) {
        w->err = true;                          /* keys go in sorted order */
    }
    strcpy(w->last_key[w->depth], key);
    if (!w->first[w->depth]) {
        putc_(w, ',');
    }
    w->first[w->depth] = false;
    putc_(w, '"');
    put(w, key, strlen(key));
    put(w, "\":", 2);
}

static void put_num(mf_jw_t *w, uint64_t v)
{
    char t[24];
    int i = 24;

    t[--i] = 0;
    do {
        t[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    put(w, t + i, strlen(t + i));
}

void mf_jw_u64(mf_jw_t *w, uint64_t v)
{
    before_value(w);
    put_num(w, v);
}

void mf_jw_i64(mf_jw_t *w, int64_t v)
{
    before_value(w);
    if (v < 0) {
        putc_(w, '-');
        put_num(w, (uint64_t)(-(v + 1)) + 1u);
    } else {
        put_num(w, (uint64_t)v);
    }
}

void mf_jw_bool(mf_jw_t *w, bool v)
{
    before_value(w);
    put(w, v ? "true" : "false", v ? 4 : 5);
}

void mf_jw_str(mf_jw_t *w, const char *s)
{
    before_value(w);
    putc_(w, '"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\' || (unsigned char)*s < 0x20) {
            w->err = true;                      /* ids and names never carry these */
            return;
        }
        putc_(w, *s);
    }
    putc_(w, '"');
}

int mf_jw_done(mf_jw_t *w)
{
    if (w->err || w->depth != 0) {
        return -1;
    }
    return (int)w->len;
}

/* ---------------------------------------------------------------- reader */

int mf_json_parse(mf_jdoc_t *d, const char *js, size_t len, mf_jtok_t *tok, int cap)
{
    int n = 0;
    int stack[MF_JW_DEPTH + 2];
    int sp = 0;
    size_t i = 0;

    d->js = js;
    d->tok = tok;
    d->cap = cap;
    while (i < len) {
        char c = js[i];

        if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == ',' || c == ':') {
            i++;
            continue;
        }
        if (n >= cap) {
            return -1;
        }
        mf_jtok_t *t = &tok[n];

        memset(t, 0, sizeof(*t));
        t->start = (int)i;
        if (c == '{' || c == '[') {
            if (sp >= MF_JW_DEPTH + 1) {
                return -1;
            }
            t->type = c == '{' ? MF_J_OBJ : MF_J_ARR;
            stack[sp++] = n;
            n++;
            i++;
        } else if (c == '}' || c == ']') {
            if (!sp) {
                return -1;
            }
            int o = stack[--sp];

            if ((tok[o].type == MF_J_OBJ) != (c == '}')) {
                return -1;
            }
            tok[o].end = (int)i + 1;
            tok[o].next = n;
            i++;
        } else if (c == '"') {
            size_t j = i + 1;

            while (j < len && js[j] != '"') {
                if (js[j] == '\\') {
                    return -1;                  /* the protocol never needs an escape */
                }
                j++;
            }
            if (j >= len) {
                return -1;
            }
            t->type = MF_J_STR;
            t->start = (int)i + 1;
            t->end = (int)j;
            t->next = n + 1;
            n++;
            i = j + 1;
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            size_t j = i + 1;

            while (j < len && js[j] >= '0' && js[j] <= '9') {
                j++;
            }
            if (j < len && (js[j] == '.' || js[j] == 'e' || js[j] == 'E')) {
                return -1;                      /* no floats on the wire */
            }
            t->type = MF_J_INT;
            t->end = (int)j;
            t->next = n + 1;
            n++;
            i = j;
        } else if (len - i >= 4 && !strncmp(js + i, "true", 4)) {
            t->type = MF_J_BOOL;
            t->end = (int)i + 4;
            t->next = n + 1;
            n++;
            i += 4;
        } else if (len - i >= 5 && !strncmp(js + i, "false", 5)) {
            t->type = MF_J_BOOL;
            t->end = (int)i + 5;
            t->next = n + 1;
            n++;
            i += 5;
        } else {
            return -1;
        }
    }
    if (sp || !n) {
        return -1;
    }
    /* sizes: the direct children of every container (object keys count once, with their value) */
    for (int k = 0; k < n; k++) {
        if (tok[k].type == MF_J_OBJ || tok[k].type == MF_J_ARR) {
            int count = 0;

            for (int c2 = k + 1; c2 < tok[k].next; c2 = tok[c2].next) {
                count++;
            }
            tok[k].size = tok[k].type == MF_J_OBJ ? count / 2 : count;
        }
    }
    d->n = n;
    return n;
}

int mf_json_get(const mf_jdoc_t *d, int obj, const char *key)
{
    if (obj < 0 || obj >= d->n || d->tok[obj].type != MF_J_OBJ) {
        return -1;
    }
    size_t kl = strlen(key);

    for (int k = obj + 1; k < d->tok[obj].next;) {
        int v = k + 1;

        if (d->tok[k].type == MF_J_STR && (size_t)(d->tok[k].end - d->tok[k].start) == kl && !strncmp(d->js + d->tok[k].start, key, kl)) {
            return v;
        }
        k = d->tok[v].next;
    }
    return -1;
}

int mf_json_first(const mf_jdoc_t *d, int arr)
{
    if (arr < 0 || arr >= d->n || d->tok[arr].type != MF_J_ARR || d->tok[arr].size == 0) {
        return -1;
    }
    return arr + 1;
}

bool mf_json_int(const mf_jdoc_t *d, int t, int64_t *out)
{
    if (t < 0 || t >= d->n || d->tok[t].type != MF_J_INT) {
        return false;
    }
    int i = d->tok[t].start;
    bool neg = d->js[i] == '-';
    uint64_t v = 0;

    if (neg) {
        i++;
    }
    if (i >= d->tok[t].end) {
        return false;
    }
    for (; i < d->tok[t].end; i++) {
        if (v > (UINT64_MAX - 9) / 10) {
            return false;
        }
        v = v * 10 + (uint64_t)(d->js[i] - '0');
    }
    if (v > (uint64_t)INT64_MAX) {
        return false;
    }
    *out = neg ? -(int64_t)v : (int64_t)v;
    return true;
}

bool mf_json_bool(const mf_jdoc_t *d, int t, bool *out)
{
    if (t < 0 || t >= d->n || d->tok[t].type != MF_J_BOOL) {
        return false;
    }
    *out = d->js[d->tok[t].start] == 't';
    return true;
}

bool mf_json_str(const mf_jdoc_t *d, int t, char *out, size_t cap)
{
    if (t < 0 || t >= d->n || d->tok[t].type != MF_J_STR) {
        return false;
    }
    size_t n = (size_t)(d->tok[t].end - d->tok[t].start);

    if (n + 1 > cap) {
        return false;
    }
    memcpy(out, d->js + d->tok[t].start, n);
    out[n] = 0;
    return true;
}

bool mf_json_streq(const mf_jdoc_t *d, int t, const char *s)
{
    return t >= 0 && t < d->n && d->tok[t].type == MF_J_STR && (size_t)(d->tok[t].end - d->tok[t].start) == strlen(s) &&
           !strncmp(d->js + d->tok[t].start, s, strlen(s));
}
