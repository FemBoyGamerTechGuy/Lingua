/*
 * util.c — string / memory helpers.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdint.h>

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) { fprintf(stderr, "lingua: out of memory (%zu bytes)\n", n); abort(); }
    return p;
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) { fprintf(stderr, "lingua: out of memory (%zu bytes)\n", n); abort(); }
    return q;
}

char *xstrdup(const char *s)
{
    char *d = strdup(s ? s : "");
    if (!d) { fprintf(stderr, "lingua: out of memory\n"); abort(); }
    return d;
}

char *xstrndup(const char *s, size_t n)
{
    char *d = strndup(s ? s : "", n);
    if (!d) { fprintf(stderr, "lingua: out of memory\n"); abort(); }
    return d;
}

char *xasprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *out = NULL;
    if (vasprintf(&out, fmt, ap) < 0) {
        va_end(ap);
        fprintf(stderr, "lingua: out of memory\n");
        abort();
    }
    va_end(ap);
    return out;
}

char *str_trim(char *s)
{
    if (!s) return s;
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '"')
        p++;
    size_t len = strlen(p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' ||
                       p[len - 1] == '\r' || p[len - 1] == '\n' || p[len - 1] == '"'))
        p[--len] = '\0';
    if (p != s) memmove(s, p, len + 1);
    return s;
}

int str_ieq(const char *a, const char *b)
{
    if (!a || !b) return a == b;
    return strcasecmp(a, b) == 0;
}

bool str_starts_with(const char *s, const char *prefix)
{
    return s && prefix && strncmp(s, prefix, strlen(prefix)) == 0;
}

bool str_ends_with(const char *s, const char *suffix)
{
    if (!s || !suffix) return false;
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

char **str_split(const char *s, char sep, size_t *n)
{
    size_t cap = 16, cnt = 0;
    char **v = xmalloc(cap * sizeof(char *));
    const char *p = s;
    while (true) {
        const char *q = strchr(p, sep);
        size_t len = q ? (size_t)(q - p) : strlen(p);
        if (cnt + 1 >= cap) { cap *= 2; v = xrealloc(v, cap * sizeof(char *)); }
        v[cnt++] = xstrndup(p, len);
        if (!q) break;
        p = q + 1;
    }
    if (n) *n = cnt;
    return v;
}

void strv_free(char **v, size_t n)
{
    if (!v) return;
    for (size_t i = 0; i < n; i++) free(v[i]);
    free(v);
}

char *str_join(const char *sep, char *const *parts, size_t n)
{
    size_t seplen = sep ? strlen(sep) : 0, total = 1;
    for (size_t i = 0; i < n; i++) total += strlen(parts[i]) + (i ? seplen : 0);
    char *out = xmalloc(total);
    out[0] = '\0';
    size_t off = 0;
    for (size_t i = 0; i < n; i++) {
        if (i && seplen) { memcpy(out + off, sep, seplen); off += seplen; }
        size_t l = strlen(parts[i]);
        memcpy(out + off, parts[i], l);
        off += l;
    }
    out[off] = '\0';
    return out;
}

char *str_replace_all(const char *in, const char *from, const char *to)
{
    if (!in || !from || !to) return xstrdup(in ? in : "");
    size_t fl = strlen(from), tl = strlen(to);
    if (fl == 0) return xstrdup(in);
    size_t count = 0;
    const char *p = in;
    while ((p = strstr(p, from)) != NULL) { count++; p += fl; }
    size_t outlen = strlen(in) + count * (tl > fl ? tl - fl : 0) + 1;
    char *out = xmalloc(outlen);
    char *w = out;
    p = in;
    while (true) {
        const char *q = strstr(p, from);
        if (!q) { strcpy(w, p); break; }
        memcpy(w, p, (size_t)(q - p));
        w += q - p;
        memcpy(w, to, tl);
        w += tl;
        p = q + fl;
    }
    return out;
}

char *size_human(uint64_t bytes)
{
    const char *units[] = { "B", "KiB", "MiB", "GiB", "TiB" };
    double v = (double)bytes;
    int u = 0;
    while (v >= 1024.0 && u < 4) { v /= 1024.0; u++; }
    char *out = xasprintf(u == 0 ? "%.0f %s" : "%.1f %s", v, units[u]);
    return out;
}

uint64_t size_parse(const char *human)
{
    if (!human || !*human) return 0;
    char *end = NULL;
    unsigned long long v = strtoull(human, &end, 10);
    if (end == human) return 0;
    if (end && *end) {
        switch (*end) {
        case 'k': case 'K': return v * 1000ULL;
        case 'M': return v * 1000ULL * 1000ULL;
        case 'G': return v * 1000ULL * 1000ULL * 1000ULL;
        case 'T': return v * 1000ULL * 1000ULL * 1000ULL * 1000ULL;
        default: return v;
        }
    }
    return v;
}

char *read_file_all(const char *path, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = xmalloc((size_t)sz + 1);
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';
    if (len_out) *len_out = rd;
    return buf;
}

int write_file_atomic(const char *path, const char *data, size_t len)
{
    char *tmp = xasprintf("%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) { free(tmp); return -1; }
    size_t wr = fwrite(data, 1, len, f);
    int rc = 0;
    if (wr != len || fflush(f) != 0 || fsync(fileno(f)) != 0) rc = -1;
    fclose(f);
    if (rc == 0) rc = rename(tmp, path);
    if (rc != 0) unlink(tmp);
    free(tmp);
    return rc;
}

bool path_exists(const char *path)
{
    struct stat st;
    return path && stat(path, &st) == 0;
}

bool is_dir(const char *path)
{
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int mkdir_p(const char *path)
{
    if (!path || !*path) return -1;
    char *copy = xstrdup(path);
    for (char *p = copy + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, 0755) != 0 && errno != EEXIST) { free(copy); return -1; }
            *p = '/';
        }
    }
    int rc = mkdir(copy, 0755);
    free(copy);
    return (rc == 0 || errno == EEXIST) ? 0 : -1;
}

int run_cmd_status(const char *cmd)
{
    if (!cmd) return -1;
    return system(cmd);
}
