/*
 * log.c — logging with sinks + step progress.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static FILE *log_fp;
static log_sink_fn sink;
static void *sink_ud;
static int progress_total_v, progress_cur;

void log_init(const char *file_path)
{
    if (log_fp) fclose(log_fp);
    log_fp = NULL;
    if (file_path) log_fp = fopen(file_path, "a");
}

void log_set_sink(log_sink_fn fn, void *userdata)
{
    sink = fn;
    sink_ud = userdata;
}

static const char *lvl_name(LogLevel lvl)
{
    switch (lvl) {
    case LOG_DEBUG: return "DEBUG";
    case LOG_INFO:  return "INFO ";
    case LOG_STEP:  return "STEP ";
    case LOG_WARN:  return "WARN ";
    case LOG_ERROR: return "ERROR";
    }
    return "?";
}

void log_msg(LogLevel lvl, const char *fmt, ...)
{
    char ts[32];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(ts, sizeof ts, "%H:%M:%S", &tm);

    va_list ap;
    va_start(ap, fmt);
    char *msg = NULL;
    if (vasprintf(&msg, fmt, ap) < 0) { va_end(ap); return; }
    va_end(ap);

    if (log_fp)
        fprintf(log_fp, "[%s] %s %s\n", ts, lvl_name(lvl), msg);

    if (sink) {
        sink(lvl, msg, sink_ud);
    } else {
        const char *prefix = (lvl == LOG_ERROR) ? "\x1b[31m" : (lvl == LOG_WARN) ? "\x1b[33m" : "";
        const char *reset = (lvl == LOG_ERROR || lvl == LOG_WARN) ? "\x1b[0m" : "";
        fprintf(stderr, "%s[%s]%s %s\n", prefix, lvl_name(lvl), reset, msg);
    }
    free(msg);
}

void log_progress_set_total(int total) { progress_total_v = total; progress_cur = 0; }
void log_progress_next(void)          { progress_cur++; }
int  log_progress_current(void)       { return progress_cur; }
int  log_progress_total(void)         { return progress_total_v; }

void log_close(void)
{
    if (log_fp) { fclose(log_fp); log_fp = NULL; }
}
