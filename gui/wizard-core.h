/*
 * wizard-core.h — toolkit-independent wizard state, page flow, validation
 * and profile mutation. NO toolkit types in here: both the X11 GUI and the
 * GTK4 GUI (and a future FDK port) drive the same core.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The core owns:
 *   - the profile (single source of truth)
 *   - the page order + per-page validation rules
 *   - daemon-independent choices that the presentation layers report
 *     back via the wizcore_set_* setters (disk picked, entries typed, ...)
 *
 * The presentation layer owns widgets, input and drawing; it calls
 * wizcore_* functions on events and re-reads state to render.
 */
#ifndef LINGUA_WIZARD_CORE_H
#define LINGUA_WIZARD_CORE_H

#include "../common/profile.h"

#include <stdbool.h>

/* page ids (same order as the phase-2 GUI; GTK parity is page-for-page) */
enum {
    WC_PAGE_WELCOME = 0,
    WC_PAGE_NETWORK,
    WC_PAGE_MAP,
    WC_PAGE_DISTRO,
    WC_PAGE_DESKTOP,
    WC_PAGE_NVIDIA,
    WC_PAGE_REPOS,
    WC_PAGE_ACCOUNT,
    WC_PAGE_STORAGE,
    WC_PAGE_BOOT,
    WC_PAGE_SUMMARY,
    WC_PAGE_PROGRESS,
    WC_PAGE_COUNT
};

/* per-page transient input that the presentation reports back
 * (entry contents live in widgets until the page is left) */
typedef struct {
    char     username[32];
    char     fullname[64];
    char     hostname[64];
    char     password[128];        /* plaintext, widget-held; hashed on Next */
    char     password2[128];
    bool     set_root_password;
    char     root_password[128];
    char     luks_pass[128];       /* storage page pair */
    char     luks_pass2[128];
    bool     swap_enabled;         /* mirrors profile until committed on Next */
} WcInputs;

typedef struct {
    LinguaProfile profile;
    WcInputs      in;
    bool          uefi;            /* from the daemon's distros reply */
    bool          is_vm;
    int           page;
    bool          online;
    char          daemon_version[32];
} WizCore;

extern WizCore WC;

void        wizcore_init(void);
int         wizcore_page(void);
void        wizcore_goto(int page);          /* unconditional jump */
/* validate the CURRENT page; returns malloc'd error or NULL; advances the
 * page when valid (mirrors the X11 wiz_next behavior) */
char       *wizcore_next(void);
char       *wizcore_validate(int page);      /* just validate, no advance */
bool        wizcore_back_allowed(void);
void        wizcore_back(void);

/* the hash op goes through the daemon; the presentation layer assigns
 * this function pointer at startup (X11: rpc hash_password; the unit
 * tests install a fake). Returns a strdup'd hash. */
extern char *(*wizcore_hash_fn)(const char *password);

#endif
