/*
 * util.h — string / memory helpers used everywhere.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_UTIL_H
#define LINGUA_UTIL_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

/* strdup that aborts on OOM (installer context: better dead than half-installed) */
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Trimming / case-insensitive compare */
char *str_trim(char *s);                 /* in-place, returns s */
int  str_ieq(const char *a, const char *b);
bool str_starts_with(const char *s, const char *prefix);
bool str_ends_with(const char *s, const char *suffix);

/* Splitting: returns malloc'd array of malloc'd strings, *n set. free with strv_free() */
char **str_split(const char *s, char sep, size_t *n);
void   strv_free(char **v, size_t n);

/* Join with separator into a malloc'd string */
char *str_join(const char *sep, char *const *parts, size_t n);

/* Replace every literal occurrence of `from` with `to` (malloc'd result).
 * Used for template expansion (fstab, limine.conf, etc.) */
char *str_replace_all(const char *in, const char *from, const char *to);

/* Human readable sizes */
char *size_human(uint64_t bytes);       /* malloc'd "32 GiB" */
uint64_t size_parse(const char *human); /* "512M" -> bytes, 0 on error */

/* Read an entire file into a malloc'd buffer (NUL-terminated). NULL on error. */
char *read_file_all(const char *path, size_t *len_out);
int   write_file_atomic(const char *path, const char *data, size_t len);
bool  path_exists(const char *path);
bool  is_dir(const char *path);

/* mkdir -p */
int mkdir_p(const char *path);

/* Run a simple command without capturing output (returns exit status, -1 on exec error) */
int run_cmd_status(const char *cmd);

#endif
