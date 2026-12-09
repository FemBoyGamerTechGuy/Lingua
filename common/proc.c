/*
 * proc.c — safe process runner.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "proc.h"
#include "lingua.h"
#include "log.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int run_argv(char *const argv[], char **out)
{
    if (!argv || !argv[0]) return -1;

    int link[2];
    if (out && pipe(link) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) {
        if (out) { close(link[0]); close(link[1]); }
        return -1;
    }
    if (pid == 0) {
        if (out) {
            dup2(link[1], STDOUT_FILENO);
            dup2(link[1], STDERR_FILENO);
            close(link[0]);
            close(link[1]);
        } else {
            /* keep normal stdout/stderr so CLI users see live output */
        }
        execvp(argv[0], argv);
        /* exec failed */
        fprintf(stderr, "lingua: cannot execute '%s': %s\n", argv[0], strerror(errno));
        _exit(127);
    }

    char *buf = NULL;
    size_t cap = 0, len = 0;
    if (out) {
        close(link[1]);
        cap = 4096;
        buf = xmalloc(cap);
        ssize_t r;
        while ((r = read(link[0], buf + len, cap - len - 1)) > 0) {
            len += (size_t)r;
            if (len + 1 >= cap) { cap *= 2; buf = xrealloc(buf, cap); }
        }
        buf[len] = '\0';
        close(link[0]);
    }

    int st = 0;
    waitpid(pid, &st, 0);
    if (out) *out = buf ? buf : xstrdup("");
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return -1;
}

bool run_or_fail(char *const argv[], char **err)
{
    LOG_DBG("run: %s", argv[0]);
    int rc = run_argv(argv, NULL);
    if (rc != 0) {
        if (err) {
            char *joined = str_join(" ", argv, 0);
            /* count items */
            size_t n = 0;
            while (argv[n]) n++;
            free(joined);
            joined = str_join(" ", argv, n);
            *err = xasprintf("command failed (%d): %s", rc, joined);
            free(joined);
        }
        return false;
    }
    return true;
}

char *run_capture(char *const argv[])
{
    char *out = NULL;
    if (run_argv(argv, &out) != 0) {
        free(out);
        return NULL;
    }
    return out;
}

/* ------------------------------------------------------------- Argv builder */

void argv_init(Argv *a, const char *first, ...)
{
    a->n = 0;
    a->v = xmalloc(8 * sizeof(char *));
    if (first) {
        a->v[a->n++] = xstrdup(first);
        va_list ap;
        va_start(ap, first);
        const char *s;
        while ((s = va_arg(ap, const char *)) != NULL)
            argv_add(a, s);
        va_end(ap);
        a->v[a->n] = NULL;
    }
}

void argv_add(Argv *a, const char *arg)
{
    if ((a->n + 2) > ((a->n + 8) & ~(size_t)7)) {
        /* grow generously: next power-ish boundary */
        size_t cap = ((a->n + 8) * 2);
        a->v = xrealloc(a->v, cap * sizeof(char *));
    }
    a->v[a->n++] = xstrdup(arg);
    a->v[a->n] = NULL;
}

void argv_addf(Argv *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *s = NULL;
    if (vasprintf(&s, fmt, ap) < 0) { va_end(ap); abort(); }
    va_end(ap);
    argv_add(a, s);
    free(s);
}

void argv_free(Argv *a)
{
    for (size_t i = 0; i < a->n; i++) free(a->v[i]);
    free(a->v);
    a->v = NULL;
    a->n = 0;
}

/* ------------------------------------------------------------- chroot runner */

int chroot_run(const char *target, char *const argv[], char **out)
{
    static const char *binds[][2] = {
        { "/dev",     "dev" },
        { "/dev/pts", "dev/pts" },
        { "/proc",    "proc" },
        { "/sys",     "sys" },
        { "/run",     "run" },
    };
    char *pre = NULL;
    for (size_t i = 0; i < sizeof binds / sizeof binds[0]; i++) {
        char *dir = xasprintf("%s/%s", target, binds[i][1]);
        if (is_dir(binds[i][0])) {
            char *cmd = xasprintf("mountpoint -q '%s' 2>/dev/null || mount --rbind '%s' '%s'",
                                  dir, binds[i][0], dir);
            int rc = run_cmd_status(cmd);
            (void)rc; /* already-mounted is fine; mount errors surface in chroot */
            free(cmd);
        }
        free(dir);
    }
    (void)pre;

    Argv a;
    argv_init(&a, "chroot", target, NULL);
    for (size_t i = 0; argv[i]; i++) argv_add(&a, argv[i]);
    int rc = run_argv(a.v, out);
    argv_free(&a);
    return rc;
}
