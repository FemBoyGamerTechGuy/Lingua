/*
 * profile.h — the JSON install profile (the ".json install type").
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A profile captures every choice the wizard makes: distro, kernel pinning,
 * locale/timezone, account, partition layout, repos, NVIDIA driver, DE,
 * bootloader... It round-trips losslessly through JSON so users can export,
 * edit, share and replay installs (unattended mode).
 */
#ifndef LINGUA_PROFILE_H
#define LINGUA_PROFILE_H

#include "json.h"
#include "lingua.h"

#include <stdbool.h>
#include <stdint.h>

/* ---- enums (stable strings in JSON, e.g. "partitioning":"guided") ---- */

typedef enum {
    PART_MODE_GUIDED = 0,   /* erase whole disk, we lay out everything */
    PART_MODE_SEMI,         /* guided sizes, user tweaks them */
    PART_MODE_MANUAL        /* full control, partition table given by user */
} PartMode;

typedef enum {
    BOOT_MODE_BIOS = 0,
    BOOT_MODE_UEFI
} BootMode;

typedef enum {
    FS_EXT4 = 0,
    FS_BTRFS,
    FS_XFS,
    FS_F2FS,
    FS_VFAT,        /* ESP / BIOS boot partition */
    FS_SWAP
} FsType;

typedef enum {
    BOOTLOADER_GRUB = 0,
    BOOTLOADER_LIMINE,
    BOOTLOADER_SYSTEMD_BOOT,
    BOOTLOADER_EFISTUB
} Bootloader;

typedef enum {
    NV_NONE = 0,        /* no driver / no NVIDIA card */
    NV_PROPRIETARY,     /* closed kernel module (distro default) */
    NV_OPEN,            /* open kernel module (NVIDIA open GPU kernel modules) */
    NV_LEGACY_390,     /* GeForce 400/500 series */
    NV_LEGACY_470,     /* GeForce 600/700 (Kepler) series */
    NV_NOUVEAU          /* free in-tree driver */
} NvDriver;

/* privilege escalation tool (phase 4) */
typedef enum {
    ESC_NONE = 0,      /* no sudo/doas: plain unprivileged user + root password
                          (or nothing — the user's explicit choice) */
    ESC_SUDO,
    ESC_DOAS
} EscTool;

typedef enum {
    DESKTOP_NONE = 0,  /* server / TTY only */
    DESKTOP_GNOME,
    DESKTOP_PLASMA,
    DESKTOP_XFCE,
    DESKTOP_LXQT,
    DESKTOP_CINNAMON,
    DESKTOP_MATE,
    DESKTOP_BUDGIE,
    DESKTOP_HYPRLAND,
    DESKTOP_SWAY,
    DESKTOP_I3
} DesktopId;

const char *esc_tool_str(EscTool t);

/* ---- one partition entry ---- */

typedef struct {
    bool     exists;       /* used when editing/validating manual layouts */
    int      number;       /* 1..N (set by sfdisk at apply time) */
    FsType   fs;
    char     mountpoint[LINGUA_MAX_PATH];
    uint64_t size_mib;     /* 0 = "rest of disk" */
    char     label[32];
} PartSpec;

/* ---- install profile ---- */

typedef struct {
    /* meta */
    char     schema[8];        /* "1" */
    char     distro[32];       /* debian, ubuntu, arch, fedora, void, nixos */
    char     release[32];      /* trixie, resolute, rolling, 45, ... */
    char     arch[16];         /* x86_64, aarch64 */
    char     kernel[32];       /* distro kernel pin ("distro" = default) */
    char     mirror[256];      /* "" = default/ fastest-tested mirror */

    /* locale */
    char     language[8];      /* en_US */
    char     locale[32];       /* en_US.UTF-8 */
    char     timezone[64];     /* Europe/Paris */
    char     country_code[8];  /* FR (picked from map in GUI) */
    char     keymap[16];       /* us */

    /* account */
    char     username[32];
    char     fullname[64];
    char     password_hash[256]; /* SHA-512 crypt (never the plaintext) */
    bool     set_root_password;
    char     root_password_hash[256];
    bool     autologin;

    /* storage */
    PartMode part_mode;
    char     target_disk[64];   /* e.g. /dev/vda */
    bool     encrypt;           /* LUKS1 on root (and /home if separate) */
    char     luks_passphrase[256]; /* socket-only; NEVER written by to_json */
    bool     luks_pass_set;
    bool     use_lvm;            /* root on LVM (VG "lingua") */
    bool     btrfs_subvols;      /* @/@home/@log/@snapshots layout */
    bool     separate_home;      /* dedicated partition/LV for /home */
    bool     swap_enabled;
    uint64_t swap_mib;
    PartSpec parts[16];
    size_t   n_parts;

    /* network (informational: installer runs from live network anyway) */
    char     wifi_ssid[64];
    bool     wifi_hidden;

    /* repos (distro-aware; e.g. nonfree=true means contrib+non-free on Debian) */
    bool     repo_nonfree;
    bool     repo_extras;       /* extras/testing style repos (RPM Fusion etc.) */
    bool     repo_multilib;
    bool     repo_testing;      /* extra-testing / -testing variants */

    /* NVIDIA */
    NvDriver nv_driver;
    bool     nv_modeset;        /* modeset=1 recommended */
    bool     nv_open_readonly;  /* open module: GSP firmware needs it */

    /* desktop */
    DesktopId desktop;
    char     display_manager[16]; /* gdm, sddm, lightdm, none */

    /* bootloader */
    Bootloader bootloader;
    bool      install_firmware_updates; /* distro-specific, e.g. ucode */

    char     hostname[64];
    bool     ssh_enabled;
    bool     handheld_scaling;    /* device preset: fractional scaling for
                                    small screens (writes Plasma kdeglobals
                                    ScaleFactor via the engines) */
    char     device_preset[32];   /* "" or steam-deck / generic-handheld */

    /* privilege escalation (phase 4) */
    EscTool  esc_tool;             /* none | sudo | doas (user's choice) */
    bool     user_privileged;       /* wheel/sudo group membership */
    bool     esc_passwordless;      /* NOPASSWD / persist — MUST be an explicit
                                       opt-in, never a default (validated) */
} LinguaProfile;

/* Build a profile with safe defaults for a distro. */
void profile_defaults(LinguaProfile *p, const char *distro);

/* Validate a profile (cross-field rules: UEFI needs ESP, manual needs parts,
 * BIOS bootloaders only GRUB/Limine, distro supports check...).
 * Returns NULL when valid, else a malloc'd error message. */
char *profile_validate(const LinguaProfile *p, bool uefi_firmware);

/* ---- JSON round-trip ---- */
JValue *profile_to_json(const LinguaProfile *p);      /* caller frees */
bool    profile_from_json(LinguaProfile *p, const JValue *j, char **err);
bool    profile_load_file(LinguaProfile *p, const char *path, char **err);
bool    profile_save_file(const LinguaProfile *p, const char *path, char **err);

/* ---- enum <-> string ---- */
const char *part_mode_str(PartMode m);
bool        part_mode_from(const char *s, PartMode *out);
const char *fs_str(FsType f);
bool        fs_from(const char *s, FsType *out);
const char *bootloader_str(Bootloader b);
bool        bootloader_from(const char *s, Bootloader *out);
const char *nv_driver_str(NvDriver d);
bool        nv_driver_from(const char *s, NvDriver *out);
const char *desktop_str(DesktopId d);
bool        desktop_from(const char *s, DesktopId *out);

/* Human-readable names for UI ("gnome" -> "GNOME") */
const char *desktop_human(DesktopId d);
const char *nv_driver_human(NvDriver d);

#endif
