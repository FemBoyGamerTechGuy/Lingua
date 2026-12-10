/*
 * engines.h — install engines: one per distro family, one interface.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every engine installs from the NETWORK (never from ISO-local packages):
 *   debootstrap  Debian, Ubuntu       (bundled on the ISO)
 *   pacstrap     Arch Linux           (arch-install-scripts bundled)
 *   dnf          Fedora               (dnf5 bundled, rpm-based)
 *   xbps         Void Linux           (xbps-static bundled)
 *   nix          NixOS                (nix static tarball bundled)
 *
 * An engine receives the mounted target and the validated profile, then:
 *   1. bootstraps the base system
 *   2. applies repository configuration (repos.*, distro-aware)
 *   3. installs NVIDIA driver packages when selected
 *   4. installs the desktop environment
 *   5. configures locale/timezone/hostname/accounts
 */
#ifndef LINGUA_ENGINES_H
#define LINGUA_ENGINES_H

#include "../catalog.h"
#include "../disks.h"

#include <stdbool.h>

typedef struct {
    const char *id;          /* "debootstrap", "pacstrap", ... */
    const char *distro;      /* which distro it serves */
    const char *binary;      /* main tool binary */
    bool bundled_on_iso;     /* ISO ships the tool */

    /* Install the base system + all profile selections into the
     * (partitioned, mounted) target.  err is malloc'd on failure. */
    bool (*install)(const LinguaProfile *p, const Disk *disk, char **err);

    /* Optional: engine-specific post-install (initramfs, bootloader hooks). */
    bool (*post_install)(const LinguaProfile *p, const Disk *disk, char **err);
} Engine;

const Engine *engine_for(const char *distro);

/* shared helpers used by the engines (implemented in engine_util.c) */
bool engine_chroot_ok(const char *target, char **err);
bool engine_set_timezone(const LinguaProfile *p, char **err);
bool engine_set_locale(const LinguaProfile *p, char **err);

/* One-shot first-boot service (locale/initramfs regen; self-removing).
 * Install at the end of every engine install. Phase 3. */
bool engine_install_firstboot(const LinguaProfile *p, char **err);
const char *firstboot_script_text(void);     /* unit-tested content */
const char *firstboot_unit_text(void);
bool engine_set_hostname(const LinguaProfile *p, char **err);
bool engine_gen_fstab(const LinguaProfile *p, char **err);
bool engine_install_nvidia(const LinguaProfile *p, char **err);
bool engine_install_desktop(const LinguaProfile *p, char **err);
bool engine_write_resolv_conf(char **err);
bool engine_configure_repos(const LinguaProfile *p, char **err);

/* xbps (Void): the static binary needs XBPS_ARCH in its environment on
 * EVERY call; these build the value/assignment from the profile arch. */
const char *xbps_arch_name(const char *profile_arch);
const char *xbps_env_assignment(const char *profile_arch);

/* individual engines */
bool engine_debootstrap_install(const LinguaProfile *p, const Disk *d, char **err);
bool engine_pacstrap_install(const LinguaProfile *p, const Disk *d, char **err);
bool engine_dnf_install(const LinguaProfile *p, const Disk *d, char **err);
bool engine_xbps_install(const LinguaProfile *p, const Disk *d, char **err);
bool engine_nix_install(const LinguaProfile *p, const Disk *d, char **err);

#endif
