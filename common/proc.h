/*
 * proc.h — safe process runner: argv arrays, never shell strings.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Everything that touches the target disk runs through run_argv() with an
 * explicit argument vector — no system("...") with interpolated strings, so
 * a weird SSID or hostname can never become a shell injection.
 */
#ifndef LINGUA_PROC_H
#define LINGUA_PROC_H

#include <stdbool.h>
#include <stdio.h>

/* Run argv (NULL-terminated). Returns exit status (>=0) or -1 on exec error.
 * When out != NULL, stdout+stderr are captured into a malloc'd string
 * (NUL-terminated) stored in *out — caller frees. Env is inherited. */
int run_argv(char *const argv[], char **out);

/* Convenience: run a command that must succeed; on failure logs the command
 * and returns false with a malloc'd error in *err (if err != NULL). */
bool run_or_fail(char *const argv[], char **err);

/* Run and return first line of stdout (malloc'd) or NULL. */
char *run_capture(char *const argv[]);

/* Helper to build NULL-terminated argv arrays on the stack-safe heap. */
typedef struct {
    char **v;      /* NULL-terminated */
    size_t n;
} Argv;
void   argv_init(Argv *a, const char *first, ...);   /* NULL ends the list */
void   argv_add(Argv *a, const char *arg);
void   argv_addf(Argv *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void   argv_free(Argv *a);

/* chroot runner: run a command inside the target chroot (target mounted at
 * LINGUA_TARGET).  Uses /proc /sys /dev binds if not yet mounted. */
int chroot_run(const char *target, char *const argv[], char **out);

#endif
