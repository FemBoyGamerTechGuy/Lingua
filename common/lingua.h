/*
 * Lingua — universal Linux installer
 * Copyright (C) 2026 FemBoyGamerTechGuy / Lingua contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Common definitions shared by the backend (linguad), the CLI and the GUI
 * frontend.  Everything here is plain C11 with no external dependencies so
 * the live ISO only needs a libc.
 */
#ifndef LINGUA_H
#define LINGUA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LINGUA_NAME          "Lingua"
#define LINGUA_VERSION       "0.1.0"
#define LINGUA_TAGLINE       "One ISO. Every distro."
#define LINGUA_KERNEL_VER    "7.3.8"      /* latest stable at build time */
#define LINGUA_SOCKET        "/run/linguad.sock"
#define LINGUA_PIDFILE       "/run/linguad.pid"
#define LINGUA_LOGDIR        "/var/log/lingua"
#define LINGUA_TARGET        "/mnt/lingua"
#define LINGUA_STATEDIR      "/var/lib/lingua"

/* JSON install profile schema */
#define LINGUA_SCHEMA_VER    "1"

/* Exit codes shared between tools */
#define LINGUA_EXIT_OK            0
#define LINGUA_EXIT_USAGE         1
#define LINGUA_EXIT_FAILED        2
#define LINGUA_EXIT_REFUSED_VM    3   /* refused: not running inside a VM */
#define LINGUA_EXIT_REFUSED_DANGER 4  /* refused: target disk looks unsafe */
#define LINGUA_EXIT_BADJSON       5

/* Maximum sizes */
#define LINGUA_MAX_DISKS      64
#define LINGUA_MAX_PARTS      128
#define LINGUA_MAX_WIFI       128
#define LINGUA_MAX_COUNTRIES  260
#define LINGUA_MAX_PATH       4096
#define LINGUA_MAX_CMDLINE    8192

#endif /* LINGUA_H */
