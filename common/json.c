/*
 * json.c — minimal JSON parser + writer.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "json.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ parser */

/* DoS hardening: maximum nesting the parser will descend into before it
 * rejects the input. A hostile client could otherwise nest arrays/objects
 * deeply enough to exhaust the C stack even under the 256 KiB line limit. */
#define JSON_MAX_DEPTH 64

typedef struct {
    const char *p;
    const char *err;
    int         depth;
} Pctx;

static JValue *p_value(Pctx *c);

static void p_skip_ws(Pctx *c)
{
    while (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r')
        c->p++;
}

static JValue *p_fail(Pctx *c, const char *msg)
{
    if (!c->err) c->err = msg;
    return NULL;
}

static JValue *p_new(JType t)
{
    JValue *v = xmalloc(sizeof *v);
    memset(v, 0, sizeof *v);
    v->type = t;
    return v;
}

JValue *json_new_object(void) { return p_new(JV_OBJECT); }
JValue *json_new_array(void)  { return p_new(JV_ARRAY); }
JValue *json_new_null(void)   { return p_new(JV_NULL); }

JValue *json_new_string(const char *s)
{
    JValue *v = p_new(JV_STRING);
    v->string = xstrdup(s);
    return v;
}

JValue *json_new_number(double d)
{
    JValue *v = p_new(JV_NUMBER);
    v->number = d;
    return v;
}

JValue *json_new_bool(bool b)
{
    JValue *v = p_new(JV_BOOL);
    v->boolean = b;
    return v;
}

/* append helper shared by arrays and objects */
static void jv_append(JValue *v, char *key, JValue *item)
{
    v->items = xrealloc(v->items, (v->n + 1) * sizeof(JValue *));
    if (v->type == JV_OBJECT) {
        v->keys = xrealloc(v->keys, (v->n + 1) * sizeof(char *));
        v->keys[v->n] = key;   /* NULL stays NULL: obj must never hold garbage */
    }
    v->items[v->n++] = item;
}

void json_arr_push(JValue *arr, JValue *val)
{
    jv_append(arr, NULL, val);
}

void json_obj_set(JValue *obj, const char *key, JValue *val)
{
    for (size_t i = 0; i < obj->n; i++) {
        if (strcmp(obj->keys[i], key) == 0) {
            json_free(obj->items[i]);
            obj->items[i] = val;
            return;
        }
    }
    jv_append(obj, xstrdup(key), val);
}

void json_obj_set_str(JValue *obj, const char *key, const char *s)
{
    json_obj_set(obj, key, json_new_string(s));
}

void json_obj_set_num(JValue *obj, const char *key, double d)
{
    json_obj_set(obj, key, json_new_number(d));
}

void json_obj_set_bool(JValue *obj, const char *key, bool b)
{
    json_obj_set(obj, key, json_new_bool(b));
}

static JValue *p_string(Pctx *c)
{
    if (*c->p != '"') return p_fail(c, "expected string");
    c->p++;
    /* First measure */
    const char *q = c->p;
    size_t cap = 16, len = 0;
    char *buf = xmalloc(cap);
    while (*q && *q != '"') {
        if (*q == '\\') {
            if (!q[1]) return p_fail(c, "unterminated escape"), (free(buf), NULL);
            q += 2;
        } else {
            q++;
        }
        len++;
    }
    if (*q != '"') { free(buf); return p_fail(c, "unterminated string"); }
    len += 8; /* slack for decoding */
    (void)cap;
    /* Now decode */
    const char *s = c->p;
    char *w = buf;
    while (*s && *s != '"') {
        if (*s == '\\') {
            s++;
            switch (*s) {
            case '"':  *w++ = '"';  break;
            case '\\': *w++ = '\\'; break;
            case '/':  *w++ = '/';  break;
            case 'b':  *w++ = '\b'; break;
            case 'f':  *w++ = '\f'; break;
            case 'n':  *w++ = '\n'; break;
            case 'r':  *w++ = '\r'; break;
            case 't':  *w++ = '\t'; break;
            case 'u': {
                if (strlen(s + 1) < 4) { free(buf); return p_fail(c, "bad \\u escape"); }
                unsigned cp = 0;
                for (int i = 1; i <= 4; i++) {
                    char h = s[i];
                    unsigned d;
                    if (h >= '0' && h <= '9') d = h - '0';
                    else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                    else { free(buf); return p_fail(c, "bad \\u escape"); }
                    cp = cp * 16 + d;
                }
                s += 4;
                /* surrogate pair */
                if (cp >= 0xD800 && cp <= 0xDBFF &&
                    s[1] == '\\' && s[2] == 'u' && strlen(s + 3) >= 4) {
                    unsigned lo = 0;
                    for (int i = 3; i <= 6; i++) {
                        char h = s[i];
                        unsigned d = (h >= '0' && h <= '9') ? (unsigned)(h - '0') :
                                     (h >= 'a' && h <= 'f') ? (unsigned)(h - 'a' + 10) :
                                     (h >= 'A' && h <= 'F') ? (unsigned)(h - 'A' + 10) : 16;
                        if (d == 16) { lo = 0; break; }
                        lo = lo * 16 + d;
                    }
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        s += 6;
                    }
                }
                /* UTF-8 encode */
                if (cp < 0x80) *w++ = (char)cp;
                else if (cp < 0x800) {
                    *w++ = (char)(0xC0 | (cp >> 6));
                    *w++ = (char)(0x80 | (cp & 0x3F));
                } else if (cp < 0x10000) {
                    *w++ = (char)(0xE0 | (cp >> 12));
                    *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
                    *w++ = (char)(0x80 | (cp & 0x3F));
                } else {
                    *w++ = (char)(0xF0 | (cp >> 18));
                    *w++ = (char)(0x80 | ((cp >> 12) & 0x3F));
                    *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
                    *w++ = (char)(0x80 | (cp & 0x3F));
                }
                break;
            }
            default: { free(buf); return p_fail(c, "bad escape"); }
            }
            s++;
        } else {
            *w++ = *s++;
        }
        if ((size_t)(w - buf) + 8 > cap) {
            cap *= 2;
            size_t off = (size_t)(w - buf);
            buf = xrealloc(buf, cap);
            w = buf + off;
        }
    }
    *w = '\0';
    c->p = s + 1;
    JValue *v = p_new(JV_STRING);
    v->string = buf;
    return v;
}

static JValue *p_number(Pctx *c)
{
    char *end = NULL;
    double d = strtod(c->p, &end);
    if (end == c->p) return p_fail(c, "bad number");
    c->p = end;
    JValue *v = p_new(JV_NUMBER);
    v->number = d;
    return v;
}

static JValue *p_object(Pctx *c)
{
    if (c->depth >= JSON_MAX_DEPTH)
        return p_fail(c, "nesting too deep (max 64)");
    c->depth++;
    JValue *o = p_new(JV_OBJECT);
    c->p++; /* '{' */
    p_skip_ws(c);
    if (*c->p == '}') { c->p++; c->depth--; return o; }
    while (true) {
        p_skip_ws(c);
        JValue *k = p_string(c);
        if (!k) { json_free(o); c->depth--; return NULL; }
        p_skip_ws(c);
        if (*c->p != ':') {
            json_free(k); json_free(o); c->depth--;
            return p_fail(c, "expected ':'");
        }
        c->p++;
        JValue *v = p_value(c);
        if (!v) { json_free(k); json_free(o); c->depth--; return NULL; }
        jv_append(o, k->string, v);
        k->string = NULL;
        json_free(k);
        p_skip_ws(c);
        if (*c->p == ',') { c->p++; continue; }
        if (*c->p == '}') { c->p++; c->depth--; return o; }
        json_free(o);
        c->depth--;
        return p_fail(c, "expected ',' or '}'");
    }
}

static JValue *p_array(Pctx *c)
{
    if (c->depth >= JSON_MAX_DEPTH)
        return p_fail(c, "nesting too deep (max 64)");
    c->depth++;
    JValue *a = p_new(JV_ARRAY);
    c->p++; /* '[' */
    p_skip_ws(c);
    if (*c->p == ']') { c->p++; c->depth--; return a; }
    while (true) {
        JValue *v = p_value(c);
        if (!v) { json_free(a); c->depth--; return NULL; }
        json_arr_push(a, v);
        p_skip_ws(c);
        if (*c->p == ',') { c->p++; continue; }
        if (*c->p == ']') { c->p++; c->depth--; return a; }
        json_free(a);
        c->depth--;
        return p_fail(c, "expected ',' or ']'");
    }
}

static JValue *p_value(Pctx *c)
{
    p_skip_ws(c);
    switch (*c->p) {
    case '{': return p_object(c);
    case '[': return p_array(c);
    case '"': return p_string(c);
    case 't':
        if (strncmp(c->p, "true", 4) == 0) { c->p += 4; return json_new_bool(true); }
        return p_fail(c, "bad literal");
    case 'f':
        if (strncmp(c->p, "false", 5) == 0) { c->p += 5; return json_new_bool(false); }
        return p_fail(c, "bad literal");
    case 'n':
        if (strncmp(c->p, "null", 4) == 0) { c->p += 4; return json_new_null(); }
        return p_fail(c, "bad literal");
    case '-': case '0' ... '9':
        return p_number(c);
    default:
        return p_fail(c, "unexpected character");
    }
}

JValue *json_parse(const char *text, const char **err)
{
    if (!text) {
        if (err) *err = "null input";
        return NULL;
    }
    Pctx c = { text, NULL, 0 };
    JValue *v = p_value(&c);
    if (!v) {
        if (err) *err = c.err ? c.err : "parse error";
        return NULL;
    }
    p_skip_ws(&c);
    if (*c.p != '\0') {
        json_free(v);
        if (err) *err = "trailing data after JSON value";
        return NULL;
    }
    return v;
}

void json_free(JValue *v)
{
    if (!v) return;
    switch (v->type) {
    case JV_OBJECT:
        for (size_t i = 0; i < v->n; i++) { free(v->keys[i]); json_free(v->items[i]); }
        free(v->keys);
        free(v->items);
        break;
    case JV_ARRAY:
        for (size_t i = 0; i < v->n; i++) json_free(v->items[i]);
        free(v->items);
        break;
    case JV_STRING:
        free(v->string);
        break;
    default:
        break;
    }
    free(v);
}

JValue *json_obj_get(const JValue *obj, const char *key)
{
    if (!obj || obj->type != JV_OBJECT) return NULL;
    for (size_t i = 0; i < obj->n; i++)
        if (strcmp(obj->keys[i], key) == 0) return obj->items[i];
    return NULL;
}

const char *json_obj_get_str(const JValue *obj, const char *key, const char *dflt)
{
    JValue *v = json_obj_get(obj, key);
    return (v && v->type == JV_STRING) ? v->string : dflt;
}

double json_obj_get_num(const JValue *obj, const char *key, double dflt)
{
    JValue *v = json_obj_get(obj, key);
    return (v && v->type == JV_NUMBER) ? v->number : dflt;
}

bool json_obj_get_bool(const JValue *obj, const char *key, bool dflt)
{
    JValue *v = json_obj_get(obj, key);
    return (v && v->type == JV_BOOL) ? v->boolean : dflt;
}

/* ------------------------------------------------------------------ writer */

static void w_indent(char **out, size_t *len, size_t *cap, int depth)
{
    for (int i = 0; i < depth * 2; i++) {
        if (*len + 2 > *cap) { *cap *= 2; *out = xrealloc(*out, *cap); }
        (*out)[(*len)++] = ' ';
    }
}

static void w_put(char **out, size_t *len, size_t *cap, const char *s)
{
    size_t l = strlen(s);
    while (*len + l + 1 > *cap) { *cap *= 2; *out = xrealloc(*out, *cap); }
    memcpy(*out + *len, s, l);
    *len += l;
}

static void w_escape(char **out, size_t *len, size_t *cap, const char *s)
{
    w_put(out, len, cap, "\"");
    for (const char *p = s; *p; p++) {
        char tmp[8];
        unsigned char ch = (unsigned char)*p;
        switch (ch) {
        case '"':  w_put(out, len, cap, "\\\""); break;
        case '\\': w_put(out, len, cap, "\\\\"); break;
        case '\b': w_put(out, len, cap, "\\b"); break;
        case '\f': w_put(out, len, cap, "\\f"); break;
        case '\n': w_put(out, len, cap, "\\n"); break;
        case '\r': w_put(out, len, cap, "\\r"); break;
        case '\t': w_put(out, len, cap, "\\t"); break;
        default:
            if (ch < 0x20) {
                snprintf(tmp, sizeof tmp, "\\u%04x", ch);
                w_put(out, len, cap, tmp);
            } else {
                tmp[0] = (char)ch; tmp[1] = '\0';
                w_put(out, len, cap, tmp);
            }
        }
    }
    w_put(out, len, cap, "\"");
}

static void w_value(const JValue *v, char **out, size_t *len, size_t *cap,
                    bool pretty, int depth)
{
    char tmp[64];
    switch (v->type) {
    case JV_NULL:   w_put(out, len, cap, "null"); break;
    case JV_BOOL:   w_put(out, len, cap, v->boolean ? "true" : "false"); break;
    case JV_NUMBER:
        if (v->number == (double)(long long)v->number &&
            v->number > -9.0e15 && v->number < 9.0e15)
            snprintf(tmp, sizeof tmp, "%lld", (long long)v->number);
        else
            snprintf(tmp, sizeof tmp, "%g", v->number);
        w_put(out, len, cap, tmp);
        break;
    case JV_STRING:
        w_escape(out, len, cap, v->string);
        break;
    case JV_ARRAY:
        if (v->n == 0) { w_put(out, len, cap, "[]"); break; }
        w_put(out, len, cap, "[");
        for (size_t i = 0; i < v->n; i++) {
            if (pretty) {
                if (i) w_put(out, len, cap, ",");
                w_put(out, len, cap, "\n");
                w_indent(out, len, cap, depth + 1);
            } else if (i) {
                w_put(out, len, cap, ",");
            }
            w_value(v->items[i], out, len, cap, pretty, depth + 1);
        }
        if (pretty) { w_put(out, len, cap, "\n"); w_indent(out, len, cap, depth); }
        w_put(out, len, cap, "]");
        break;
    case JV_OBJECT:
        if (v->n == 0) { w_put(out, len, cap, "{}"); break; }
        w_put(out, len, cap, "{");
        for (size_t i = 0; i < v->n; i++) {
            if (pretty) {
                if (i) w_put(out, len, cap, ",");
                w_put(out, len, cap, "\n");
                w_indent(out, len, cap, depth + 1);
            } else if (i) {
                w_put(out, len, cap, ",");
            }
            w_escape(out, len, cap, v->keys[i]);
            w_put(out, len, cap, pretty ? ": " : ":");
            w_value(v->items[i], out, len, cap, pretty, depth + 1);
        }
        if (pretty) { w_put(out, len, cap, "\n"); w_indent(out, len, cap, depth); }
        w_put(out, len, cap, "}");
        break;
    }
}

char *json_write(const JValue *v, bool pretty)
{
    size_t cap = 256, len = 0;
    char *out = xmalloc(cap);
    out[0] = '\0';
    w_value(v, &out, &len, &cap, pretty, 0);
    if (len + 1 > cap) out = xrealloc(out, len + 1);
    out[len] = '\0';
    return out;
}
