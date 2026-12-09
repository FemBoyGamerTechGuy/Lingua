/*
 * wizard.h — shared state for the 12-page installer GUI.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_WIZARD_H
#define LINGUA_WIZARD_H

#include "../common/profile.h"
#include "xui.h"

#include <stdbool.h>

/* page ids */
enum {
    PAGE_WELCOME = 0,
    PAGE_NETWORK,
    PAGE_MAP,
    PAGE_DISTRO,
    PAGE_DESKTOP,
    PAGE_NVIDIA,
    PAGE_REPOS,
    PAGE_ACCOUNT,
    PAGE_STORAGE,
    PAGE_BOOT,
    PAGE_SUMMARY,
    PAGE_PROGRESS,
    PAGE_COUNT
};

typedef struct {
    LinguaProfile  profile;          /* the single source of truth */
    bool           uefi;             /* firmware, from the daemon */
    bool           is_vm;
    int            page;
    /* daemon connection */
    int            sock;
    char          *daemon_version;
    /* network page */
    bool           online;
    /* per-page widget handles are kept by wizard.c directly */
} WizardState;

extern WizardState W;

/* wizard.c entry: builds all pages and runs the loop */
int wizard_main(int argc, char **argv);

/* helpers shared across page builders */
void wiz_next(void);
void wiz_back(void);
void wiz_goto(int page);
void wiz_refresh(void);          /* rebuild current page content */

/* daemon client (daemon.c) */
bool daemon_connect(const char *socket_path);
void daemon_disconnect(void);
JValue *rpc(const char *op, const char *json_extra);   /* caller frees */
JValue *rpc_profile(const char *op, JValue *profile);  /* caller frees both */
const char *daemon_socket_default(void);

/* validation shown inline on pages; returns malloc'd error or NULL */
char *wiz_validate_current(void);

/* pages (page impls in wizard.c) */
void pages_build_all(void);

#endif
