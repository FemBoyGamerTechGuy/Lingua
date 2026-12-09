/*
 * log.h — logging with per-call progress callbacks (GUI listens to these).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_LOG_H
#define LINGUA_LOG_H

#include <stdbool.h>

typedef enum {
    LOG_DEBUG = 0,
    LOG_INFO,
    LOG_STEP,      /* "Step 12/20: installing base system" — GUI progress */
    LOG_WARN,
    LOG_ERROR
} LogLevel;

/* Called for every log line; used by CLI (prints) and GUI (forwards). */
typedef void (*log_sink_fn)(LogLevel lvl, const char *msg, void *userdata);

void   log_init(const char *file_path);   /* optional persistent log file */
void   log_set_sink(log_sink_fn fn, void *userdata);
void   log_msg(LogLevel lvl, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define LOG_DBG(...) log_msg(LOG_DEBUG, __VA_ARGS__)
#define LOG_INF(...) log_msg(LOG_INFO,  __VA_ARGS__)
#define LOG_STEP(...) log_msg(LOG_STEP, __VA_ARGS__)
#define LOG_WARN(...) log_msg(LOG_WARN, __VA_ARGS__)
#define LOG_ERR(...) log_msg(LOG_ERROR, __VA_ARGS__)

/* Total step count for progress reporting: the installer sets this so both
 * CLI and GUI can render "Step k of N". */
void   log_progress_set_total(int total);
void   log_progress_next(void);
int    log_progress_current(void);
int    log_progress_total(void);

/* Flush log file */
void   log_close(void);

#endif
