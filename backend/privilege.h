/*
 * privilege.h — privilege escalation setup: sudo / doas / none.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Phase 4 rules (docs/SECURITY.md):
 *   - the tool, the privileged flag and passwordless are ALWAYS the user's
 *     explicit choice; defaults are none/unprivileged/with-password
 *   - sudoers snippets go to /etc/sudoers.d/lingua, mode 0440, validated
 *     with `visudo -cf` BEFORE they are left in place
 *   - doas config goes to /etc/doas.conf, mode 0400, validated with
 *     `doas -C` (opendoas). Wrong-permission configs are refused.
 *   - the created user gets wheel (arch/fedora/void/nixos) or sudo
 *     (debian/ubuntu) via usermod inside the chroot
 */
#ifndef LINGUA_PRIVILEGE_H
#define LINGUA_PRIVILEGE_H

#include "profile.h"

#include <stdbool.h>

/* Per-distro package that provides the chosen tool ("sudo", "opendoas" or
 * "doas" depending on what the distro actually ships). */
const char *privilege_package(const char *distro, EscTool tool);

/* Admin group whose members may escalate ("wheel" or "sudo"). */
const char *privilege_group(const char *distro);

/* sudoers snippet for the profile (malloc'd; NULL when not applicable).
 * Passwordless only when the user explicitly chose it. */
char *privilege_sudoers_text(const LinguaProfile *p);

/* doas.conf content (malloc'd; NULL when not applicable). */
char *privilege_doas_text(const LinguaProfile *p);

/* Apply privilege setup inside the mounted target (chroot):
 *  1. install the tool package
 *  2. usermod -aG <group> <username>  (when privileged)
 *  3. write + VALIDATE the config (visudo -c / doas -C); a config that
 *     fails validation is removed and the install fails — never leave a
 *     broken sudoers on disk.
 * NixOS is skipped here: its engine renders security.sudo/doas options
 * into configuration.nix instead.
 */
bool privilege_apply_chroot(const LinguaProfile *p, char **err);

/* NixOS configuration.nix lines for the privilege section (malloc'd, may be
 * empty). */
char *privilege_nix_text(const LinguaProfile *p);

#endif
