/*
 * wizard-core.c — the wizard without a toolkit: page flow + validation.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Both GUIs (X11/xui today, GTK4 in phase 5) drive this core:
 *   - the toolkit reports user input through wizcore inputs (WcInputs)
 *   - on "Next", the toolkit calls wizcore_next(); the returned error
 *     (or NULL + page advance) drives what it renders
 *
 * Kept deliberately free of gui/xui.h and gtk includes so a future FDK
 * port links the same object.
 */
#include "wizard-core.h"
#include "../backend/bootloader.h"
#include "../common/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

WizCore WC;

/* set by the presentation layer; must crypt() the password (daemon op) */
char *(*wizcore_hash_fn)(const char *password) = NULL;

void wizcore_init(void)
{
    memset(&WC, 0, sizeof WC);
    profile_defaults(&WC.profile, "debian");
    WC.page = WC_PAGE_WELCOME;
}

int wizcore_page(void) { return WC.page; }

void wizcore_goto(int page)
{
    if (page >= 0 && page < WC_PAGE_COUNT) WC.page = page;
}

bool wizcore_back_allowed(void)
{
    return WC.page != WC_PAGE_WELCOME && WC.page != WC_PAGE_PROGRESS;
}

void wizcore_back(void)
{
    if (!wizcore_back_allowed()) return;
    if (WC.page > 0) WC.page--;
}

/* hash the typed passwords into the profile at the account-page boundary;
 * plaintext never leaves the widgets + this struct */
static bool commit_account_passwords(void)
{
    if (!WC.in.password[0]) return false;
    if (strcmp(WC.in.password, WC.in.password2) != 0) return false;
    if (!wizcore_hash_fn) return false;
    char *hash = wizcore_hash_fn(WC.in.password);
    if (!hash) return false;
    snprintf(WC.profile.password_hash, sizeof WC.profile.password_hash, "%s", hash);
    free(hash);
    if (WC.in.set_root_password && WC.in.root_password[0]) {
        char *rhash = wizcore_hash_fn(WC.in.root_password);
        if (rhash) {
            snprintf(WC.profile.root_password_hash,
                     sizeof WC.profile.root_password_hash, "%s", rhash);
            WC.profile.set_root_password = true;
            free(rhash);
        }
    } else {
        WC.profile.set_root_password = false;
    }
    memset(WC.in.password, 0, sizeof WC.in.password);
    memset(WC.in.password2, 0, sizeof WC.in.password2);
    memset(WC.in.root_password, 0, sizeof WC.in.root_password);
    return true;
}

char *wizcore_validate(int page)
{
    switch (page) {
    case WC_PAGE_ACCOUNT:
        if (!WC.profile.username[0])
            return xasprintf("Enter a username.");
        if (!WC.profile.password_hash[0] && !WC.in.set_root_password) {
            if (!commit_account_passwords())
                return xasprintf("Enter a password (twice).");
        }
        if (WC.in.set_root_password && !WC.in.root_password[0] &&
            !WC.profile.root_password_hash[0])
            return xasprintf("Enter the root password.");
        break;

    case WC_PAGE_STORAGE:
        if (!WC.profile.target_disk[0])
            return xasprintf("Select a target disk.");
        if (WC.profile.encrypt) {
            if (!WC.in.luks_pass[0])
                return xasprintf("Enter a disk passphrase (it unlocks the disk at boot).");
            if (strcmp(WC.in.luks_pass, WC.in.luks_pass2) != 0)
                return xasprintf("The disk passphrases do not match.");
            /* stash into the profile (socket-only field; never exported) */
            snprintf(WC.profile.luks_passphrase, sizeof WC.profile.luks_passphrase,
                     "%s", WC.in.luks_pass);
            WC.profile.luks_pass_set = true;
        }
        break;

    case WC_PAGE_BOOT:
        if (!WC.uefi && (WC.profile.bootloader == BOOTLOADER_SYSTEMD_BOOT ||
                         WC.profile.bootloader == BOOTLOADER_EFISTUB))
            return xasprintf("systemd-boot and EFISTUB need UEFI; "
                             "BIOS systems support GRUB or Limine.");
        break;

    default:
        break;
    }
    /* The full profile_validate gates at the boundary pages only
     * (mirrors the phase-2 wizard; the daemon re-validates on install). */
    if (page == WC_PAGE_SUMMARY || page == WC_PAGE_PROGRESS) {
        char *v = profile_validate(&WC.profile, WC.uefi);
        return v;
    }
    return NULL;
}

char *wizcore_next(void)
{
    char *err = wizcore_validate(WC.page);
    if (err) return err;
    if (WC.page < WC_PAGE_PROGRESS) WC.page++;
    return NULL;
}
