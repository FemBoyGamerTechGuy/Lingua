/*
 * catalog.h — the distro catalog: distro-aware repos, NVIDIA driver
 * packages, desktop packages, release/mirror data.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * All package names were verified against live repos on 2026-12-09:
 *   - Debian trixie non-free: nvidia-driver, nvidia-legacy-check,
 *     nvidia-tesla-535-driver (Tesla/older), nvidia-kernel-dkms
 *   - Ubuntu 26.04 (resolute) restricted: nvidia-driver-570{-open,}, -580{-open,}, -535{-open,}
 *   - Arch extra: nvidia-open 620.85.02, nvidia-open-dkms, nvidia-utils,
 *     nvidia-settings (proprietary 'nvidia' package line was retired)
 *   - Void nonfree: nvidia 620.85.02, nvidia-dkms, nvidia390-dkms, nvidia470-dkms
 *   - Fedora (RPM Fusion): akmod-nvidia / xorg-x11-drv-nvidia, akmod-nvidia-open
 */
#ifndef LINGUA_CATALOG_H
#define LINGUA_CATALOG_H

#include "lingua.h"
#include "profile.h"

#include <stdbool.h>
#include <stdint.h>

/* ---- repos ---- */

typedef struct {
    const char *id;        /* profile field name: nonfree / extras / multilib / testing */
    const char *name;      /* UI label */
    const char *desc;      /* shown in the (i) info popover */
    bool needed_for_nvidia;
    bool default_on;
} RepoToggle;

/* Which toggles apply to a distro (the UI only shows these). */
const RepoToggle *catalog_repos_for(const char *distro, size_t *n);

/* Apply repo state to the freshly-bootstrapped target (chrooted commands
 * are assembled by the engine, not here — this just returns data). */

/* ---- NVIDIA ---- */

typedef struct {
    NvDriver    driver;        /* NV_* selector this entry serves */
    const char *summary;       /* one-line UI text */
    const char *packages[6];   /* distro package names (NULL-terminated) */
    const char *cards;        /* which GPUs it serves */
} NvChoice;

/* Distro-aware driver choices (user picks; UI marks the recommended one). */
const NvChoice *catalog_nv_choices(const char *distro, size_t *n);
NvDriver catalog_nv_recommended(const char *distro);

/* Long-form explanation for the guide / GUI info panel. Caller frees. */
char *catalog_nv_explain(NvDriver d, const char *distro);

/* ---- desktops ---- */

typedef struct {
    DesktopId   desktop;
    const char *packages[8];  /* distro package names, NULL-terminated */
    const char *display_manager;  /* default DM to install with it */
} DeChoice;

const DeChoice *catalog_de_for(const char *distro, DesktopId d);

/* ---- device presets (phase 3: Steam Deck / handhelds) ---- */

typedef struct {
    const char *id;         /* "steam-deck", "generic-handheld" */
    const char *name;       /* UI label */
    const char *desc;       /* what it configures */
    const char *distro;     /* recommended distro id ("" = keep current) */
    DesktopId  desktop;     /* recommended desktop session */
    const char *display_manager;
    bool        fractional_scaling;   /* 125-150% scale for 7in screens */
    const char *extra_pkgs[6];       /* distro-agnostic-ish package hints,
                                        resolved per distro at install */
} DevicePreset;

const DevicePreset *catalog_presets(size_t *n);
const DevicePreset *catalog_preset(const char *id);
/* Patch a profile in place with the preset (keeps disk/account choices). */
bool profile_apply_preset(LinguaProfile *p, const char *preset_id, char **err);

/* ---- distro metadata ---- */

typedef struct {
    const char *id;          /* debian, ubuntu, arch, fedora, void, nixos */
    const char *name;         /* "Debian 13 (trixie)" */
    const char *family;       /* debian / arch / rpm / independent / declarative */
    const char *engine;      /* debootstrap / pacstrap / dnf / xbps / nix */
    const char *releases[4];  /* supported release strings, NULL-terminated */
    const char *mirror;      /* primary mirror used by the engine */
    uint64_t    min_disk_mib; /* minimum target disk size */
    bool        supports_bios;/* can still boot BIOS/MBR */
} DistroInfo;

const DistroInfo *catalog_distro(const char *id);
const DistroInfo **catalog_all(size_t *n);

/* Distro-specific boot config templates (limine/grub entries). */
char *catalog_boot_kernel_args(const char *distro);   /* malloc'd cmdline */

#endif
