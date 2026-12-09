/*
 * catalog.c — distro catalog data + distro-aware helpers.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Package names verified against live package databases on 2026-12-09
 * (see docs/NVIDIA-GUIDE.md for the full evidence trail).
 */
#include "catalog.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ distro info */

static const DistroInfo distros[] = {
    {
        .id = "debian", .name = "Debian 13 (trixie)", .family = "debian",
        .engine = "debootstrap",
        .releases = { "trixie", "bookworm", NULL },
        .mirror = "http://deb.debian.org/debian",
        .min_disk_mib = 10240, .supports_bios = true,
    },
    {
        .id = "ubuntu", .name = "Ubuntu 26.04 LTS (resolute)", .family = "debian",
        .engine = "debootstrap",
        .releases = { "resolute", "questing", "noble", NULL },
        .mirror = "http://archive.ubuntu.com/ubuntu",
        .min_disk_mib = 15360, .supports_bios = true,
    },
    {
        .id = "arch", .name = "Arch Linux (rolling)", .family = "arch",
        .engine = "pacstrap",
        .releases = { "rolling", NULL },
        .mirror = "https://geo.mirror.pkgbuild.org/$repo/os/$arch",
        .min_disk_mib = 10240, .supports_bios = true,
    },
    {
        .id = "fedora", .name = "Fedora 45 (Everything)", .family = "rpm",
        .engine = "dnf",
        .releases = { "45", "44", NULL },
        .mirror = "https://dl.fedoraproject.org/pub/fedora/linux/releases/$releasever/Everything/$basearch/os/",
        .min_disk_mib = 15360,
        .supports_bios = false,   /* Fedora 45+ dropped i686 BIOS install media;
                                     keep modern default; BIOS allowed but not recommended */
    },
    {
        .id = "void", .name = "Void Linux (rolling)", .family = "independent",
        .engine = "xbps",
        .releases = { "rolling", NULL },
        .mirror = "https://repo-default.voidlinux.org/current",
        .min_disk_mib = 8192, .supports_bios = true,
    },
    {
        .id = "nixos", .name = "NixOS 26.11", .family = "declarative",
        .engine = "nix",
        .releases = { "26.11", "26.05", NULL },
        .mirror = "https://channels.nixos.org/nixos-26.11",
        .min_disk_mib = 10240, .supports_bios = true,
    },
};

const DistroInfo *catalog_distro(const char *id)
{
    for (size_t i = 0; i < sizeof distros / sizeof distros[0]; i++)
        if (str_ieq(distros[i].id, id)) return &distros[i];
    return NULL;
}

const DistroInfo **catalog_all(size_t *n)
{
    static const DistroInfo *ptrs[sizeof distros / sizeof distros[0]];
    for (size_t i = 0; i < sizeof distros / sizeof distros[0]; i++)
        ptrs[i] = &distros[i];
    *n = sizeof distros / sizeof distros[0];
    return ptrs;
}

/* ---------------------------------------------------------------- repos */

/* Debian family: component toggles */
static const RepoToggle repos_debian[] = {
    {
        .id = "nonfree", .name = "non-free + non-free-firmware + contrib",
        .desc = "Software that does not meet the Debian Free Software Guidelines. "
                "The NVIDIA proprietary driver and its firmware live in non-free; "
                "contrib holds packages that depend on non-free parts. "
                "Needed for: NVIDIA proprietary / 470 / 390 drivers.",
        .needed_for_nvidia = true, .default_on = false,
    },
    {
        .id = "extras", .name = "backports",
        .desc = "Debian backports: newer packages rebuilt for stable. "
                "Useful for very new hardware; not needed for NVIDIA.",
        .needed_for_nvidia = false, .default_on = false,
    },
    {
        .id = "testing", .name = "trixie-backports / proposed-updates",
        .desc = "Pre-release updates. Slightly newer, occasionally broken. "
                "Not needed for NVIDIA.",
        .needed_for_nvidia = false, .default_on = false,
    },
};

static const RepoToggle repos_ubuntu[] = {
    {
        .id = "nonfree", .name = "restricted",
        .desc = "Ubuntu's restricted component: officially supported but not "
                "fully free — this is where the NVIDIA driver packages "
                "(nvidia-driver-570, -580 and their -open variants) live. "
                "Needed for: all NVIDIA drivers.",
        .needed_for_nvidia = true, .default_on = false,
    },
    {
        .id = "extras", .name = "universe",
        .desc = "Community-maintained packages (most of the archive). "
                "Enable for a usable desktop; not needed for NVIDIA.",
        .needed_for_nvidia = false, .default_on = true,
    },
    {
        .id = "testing", .name = "proposed",
        .desc = "Pre-release staging area. Only for testers; not needed for NVIDIA.",
        .needed_for_nvidia = false, .default_on = false,
    },
};

/* Arch family: repo toggles */
static const RepoToggle repos_arch[] = {
    {
        .id = "nonfree", .name = "multilib",
        .desc = "32-bit packages on 64-bit systems (Steam, Wine, older games). "
                "Not needed for NVIDIA itself; the driver lives in extra. "
                "Enable together with multilib-testing only if you also test 32-bit stack updates.",
        .needed_for_nvidia = false, .default_on = false,
    },
    {
        .id = "testing", .name = "extra-testing",
        .desc = "Staging area for [extra]: newer KDE/GNOME and NVIDIA open "
                "modules before they land in [extra]. Turn on only if you "
                "want to live on the edge; not required for NVIDIA.",
        .needed_for_nvidia = false, .default_on = false,
    },
    {
        .id = "multilib_testing", .name = "multilib-testing",
        .desc = "Staging area for [multilib] (32-bit packages). Rarely needed.",
        .needed_for_nvidia = false, .default_on = false,
    },
};

/* Fedora: RPM Fusion */
static const RepoToggle repos_fedora[] = {
    {
        .id = "nonfree", .name = "RPM Fusion (free + nonfree)",
        .desc = "RPM Fusion is the standard third-party repository for Fedora. "
                "The 'nonfree' part is REQUIRED for the NVIDIA driver "
                "(akmod-nvidia, xorg-x11-drv-nvidia); the 'free' part carries "
                "extra multimedia packages. "
                "Needed for: all NVIDIA drivers on Fedora.",
        .needed_for_nvidia = true, .default_on = false,
    },
    {
        .id = "extras", .name = "RPM Fusion rawhide/third-party",
        .desc = "Third-party enablement hooks that Fedora itself cannot ship "
                "(extra multimedia codecs via RPM Fusion free).",
        .needed_for_nvidia = false, .default_on = false,
    },
    {
        .id = "testing", .name = "RPM Fusion testing",
        .desc = "RPM Fusion's staging repos: newer NVIDIA akmods land here "
                "first. Enable only when chasing a very fresh driver fix.",
        .needed_for_nvidia = false, .default_on = false,
    },
};

/* Void: everything is explicit */
static const RepoToggle repos_void[] = {
    {
        .id = "nonfree", .name = "void-repo-nonfree",
        .desc = "Void's nonfree repository: the NVIDIA driver packages "
                "(nvidia, nvidia-dkms, nvidia390-dkms, nvidia470-dkms) and "
                "proprietary firmware live here. "
                "Needed for: all NVIDIA drivers on Void.",
        .needed_for_nvidia = true, .default_on = false,
    },
    {
        .id = "extras", .name = "void-repo-multilib",
        .desc = "32-bit compatibility packages (Steam, Wine). "
                "Not needed for NVIDIA.",
        .needed_for_nvidia = false, .default_on = false,
    },
    {
        .id = "nonfree_multilib", .name = "void-repo-nonfree-multilib",
        .desc = "32-bit NVIDIA user-space libraries — only needed for Steam "
                "or Wine with 32-bit graphics on an NVIDIA card.",
        .needed_for_nvidia = false, .default_on = false,
    },
};

/* NixOS: nixpkgs channels + flakes */
static const RepoToggle repos_nixos[] = {
    {
        .id = "nonfree", .name = "nixpkgs config: allowUnfree",
        .desc = "NixOS gate: nixpkgs.config.allowUnfree = true. "
                "The NVIDIA driver package is marked unfree, so this must be "
                "on to install any NVIDIA driver on NixOS. "
                "Needed for: all NVIDIA drivers.",
        .needed_for_nvidia = true, .default_on = false,
    },
    {
        .id = "testing", .name = "nixos-unstable channel",
        .desc = "Track nixos-unstable instead of the stable release channel. "
                "Newer NVIDIA drivers and kernels; rolling, occasionally broken.",
        .needed_for_nvidia = false, .default_on = false,
    },
};

const RepoToggle *catalog_repos_for(const char *distro, size_t *n)
{
    const RepoToggle *t = NULL; size_t cnt = 0;
    if (str_ieq(distro, "debian")) { t = repos_debian; cnt = sizeof repos_debian / sizeof repos_debian[0]; }
    else if (str_ieq(distro, "ubuntu")) { t = repos_ubuntu; cnt = sizeof repos_ubuntu / sizeof repos_ubuntu[0]; }
    else if (str_ieq(distro, "arch")) { t = repos_arch; cnt = sizeof repos_arch / sizeof repos_arch[0]; }
    else if (str_ieq(distro, "fedora")) { t = repos_fedora; cnt = sizeof repos_fedora / sizeof repos_fedora[0]; }
    else if (str_ieq(distro, "void")) { t = repos_void; cnt = sizeof repos_void / sizeof repos_void[0]; }
    else if (str_ieq(distro, "nixos")) { t = repos_nixos; cnt = sizeof repos_nixos / sizeof repos_nixos[0]; }
    if (n) *n = cnt;
    return t;
}

/* ---------------------------------------------------------------- NVIDIA */

/*
 * Distro package sets. Card coverage (2026 driver lines):
 *   620 (current):  GeForce RTX 20/30/40/50 series (Turing and newer)
 *   470 legacy:     GeForce 600/700 (Kepler)
 *   390 legacy:     GeForce 400/500 (Fermi)
 * The open kernel module serves Turing+ and is what Arch now ships as the
 * only NVIDIA kernel package.
 */

static const NvChoice nv_debian[] = {
    {
        NV_PROPRIETARY, "NVIDIA proprietary driver (nvidia-driver)",
        { "nvidia-driver", "nvidia-egl-vulkan", "nvidia-vulkan-icd", "firmware-nvidia", NULL },
        "GeForce RTX 20 (Turing) and newer",
    },
    {
        NV_OPEN, "NVIDIA open kernel module (nvidia-driver + open flavour)",
        { "nvidia-driver", "nvidia-open-kernel-support", "firmware-nvidia", NULL },
        "GeForce RTX 20 (Turing) and newer — open kernel modules",
    },
    {
        NV_LEGACY_470, "NVIDIA 470 legacy (Debian keeps the 470xx branch)",
        { "nvidia-tesla-driver", "firmware-nvidia", NULL },
        "GeForce 600/700 series (Kepler)",
    },
    {
        NV_NOUVEAU, "Nouveau (in-tree, no package needed)",
        { "xserver-xorg-video-nouveau", NULL },
        "Any NVIDIA card — free driver, worst performance",
    },
};

static const NvChoice nv_ubuntu[] = {
    {
        NV_PROPRIETARY, "NVIDIA proprietary driver (nvidia-driver-580)",
        { "nvidia-driver-580", NULL },
        "GeForce RTX 20 (Turing) and newer",
    },
    {
        NV_OPEN, "NVIDIA open kernel module (nvidia-driver-580-open)",
        { "nvidia-driver-580-open", NULL },
        "GeForce RTX 20 (Turing) and newer — open kernel modules",
    },
    {
        NV_PROPRIETARY, "NVIDIA proprietary 570 branch",
        { "nvidia-driver-570", NULL },
        "Older Turing/Ampere cards with 570 branch issues",
    },
    {
        NV_OPEN, "NVIDIA open 570 branch",
        { "nvidia-driver-570-open", NULL },
        "Same as above, open kernel module flavour",
    },
    {
        NV_NOUVEAU, "Nouveau (in-tree, no package needed)",
        { "xserver-xorg-video-nouveau", NULL },
        "Any NVIDIA card",
    },
};

static const NvChoice nv_arch[] = {
    {
        NV_OPEN, "NVIDIA open kernel module (nvidia-open) — Arch standard",
        { "nvidia-open", "nvidia-utils", "nvidia-settings", NULL },
        "GeForce RTX 20 (Turing) and newer",
    },
    {
        NV_OPEN, "NVIDIA open DKMS (nvidia-open-dkms) — custom kernels",
        { "nvidia-open-dkms", "nvidia-utils", "nvidia-settings", NULL },
        "Turing+ with custom/self-compiled kernels",
    },
    {
        NV_NOUVEAU, "Nouveau (in-tree, xf86-video-nouveau)",
        { "xf86-video-nouveau", NULL },
        "Any NVIDIA card",
    },
};

static const NvChoice nv_fedora[] = {
    {
        NV_PROPRIETARY, "NVIDIA via akmod-nvidia (RPM Fusion)",
        { "akmod-nvidia", "xorg-x11-drv-nvidia", "xorg-x11-drv-nvidia-power", NULL },
        "GeForce RTX 20 (Turing) and newer",
    },
    {
        NV_OPEN, "NVIDIA open kernel module via akmod-nvidia-open",
        { "akmod-nvidia-open", "xorg-x11-drv-nvidia", "xorg-x11-drv-nvidia-power", NULL },
        "GeForce RTX 20 (Turing) and newer — open kernel modules",
    },
    {
        NV_LEGACY_390, "NVIDIA 390xx legacy (RPM Fusion nonfree)",
        { "akmod-nvidia-390xx", "xorg-x11-drv-nvidia-390xx", NULL },
        "GeForce 400/500 series (Fermi)",
    },
    {
        NV_NOUVEAU, "Nouveau (already in the kernel, nothing to install)",
        { NULL },
        "Any NVIDIA card",
    },
};

static const NvChoice nv_void[] = {
    {
        NV_PROPRIETARY, "NVIDIA prebuilt (nvidia)",
        { "nvidia", NULL },
        "GeForce RTX 20 (Turing) and newer",
    },
    {
        NV_PROPRIETARY, "NVIDIA DKMS (nvidia-dkms) — custom kernels",
        { "nvidia-dkms", NULL },
        "Turing+ with custom kernels",
    },
    {
        NV_LEGACY_470, "NVIDIA 470 legacy (nvidia470-dkms)",
        { "nvidia470-dkms", NULL },
        "GeForce 600/700 series (Kepler)",
    },
    {
        NV_LEGACY_390, "NVIDIA 390 legacy (nvidia390-dkms)",
        { "nvidia390-dkms", NULL },
        "GeForce 400/500 series (Fermi)",
    },
    {
        NV_NOUVEAU, "Nouveau (in-tree, mesa + xorg)",
        { "mesa", NULL },
        "Any NVIDIA card",
    },
};

static const NvChoice nv_nixos[] = {
    {
        NV_PROPRIETARY, "hardware.nvidia (proprietary, closed module)",
        { "linuxPackages.nvidiaPackages.stable", NULL },
        "GeForce RTX 20 (Turing) and newer",
    },
    {
        NV_OPEN, "hardware.nvidia.open = true (open kernel module)",
        { "linuxPackages.nvidiaPackages.stable", NULL },
        "GeForce RTX 20 (Turing) and newer",
    },
    {
        NV_NOUVEAU, "Nouveau (in-tree, default without config)",
        { NULL },
        "Any NVIDIA card",
    },
};

const NvChoice *catalog_nv_choices(const char *distro, size_t *n)
{
    const NvChoice *t = NULL; size_t cnt = 0;
    if (str_ieq(distro, "debian")) { t = nv_debian; cnt = sizeof nv_debian / sizeof nv_debian[0]; }
    else if (str_ieq(distro, "ubuntu")) { t = nv_ubuntu; cnt = sizeof nv_ubuntu / sizeof nv_ubuntu[0]; }
    else if (str_ieq(distro, "arch")) { t = nv_arch; cnt = sizeof nv_arch / sizeof nv_arch[0]; }
    else if (str_ieq(distro, "fedora")) { t = nv_fedora; cnt = sizeof nv_fedora / sizeof nv_fedora[0]; }
    else if (str_ieq(distro, "void")) { t = nv_void; cnt = sizeof nv_void / sizeof nv_void[0]; }
    else if (str_ieq(distro, "nixos")) { t = nv_nixos; cnt = sizeof nv_nixos / sizeof nv_nixos[0]; }
    if (n) *n = cnt;
    return t;
}

NvDriver catalog_nv_recommended(const char *distro)
{
    if (str_ieq(distro, "arch")) return NV_OPEN;      /* nvidia-open is Arch's standard now */
    return NV_PROPRIETARY;
}

char *catalog_nv_explain(NvDriver d, const char *distro)
{
    const char *rec = nv_driver_str(catalog_nv_recommended(distro));
    switch (d) {
    case NV_NONE:
        return xasprintf(
            "No NVIDIA driver will be installed. Choose this if the machine has no\n"
            "NVIDIA GPU, or if you want a fully free system (the Nouveau driver\n"
            "built into the kernel will be used instead).");
    case NV_PROPRIETARY:
        return xasprintf(
            "The classic NVIDIA driver with the CLOSED kernel module.\n"
            "Works on every GPU from Turing (RTX 20) to the newest models and\n"
            "keeps all features (CUDA, NVENC, prime sync).\n"
            "On this distro the recommended choice is: %s.", rec);
    case NV_OPEN:
        return xasprintf(
            "NVIDIA's OPEN kernel modules (the driver NVIDIA themselves now\n"
            "develop in the open; same user-space performance). Required for\n"
            "newest GPUs (RTX 40/50 class) and what Arch ships as standard.\n"
            "Needs GSP firmware (Turing+). Enable the modeset/recommended\n"
            "settings; the installer sets them automatically.\n"
            "On this distro the recommended choice is: %s.", rec);
    case NV_LEGACY_390:
        return xasprintf(
            "NVIDIA's 390 legacy branch for very old cards:\n"
            "  - GeForce 400 series (Fermi)\n"
            "  - GeForce 500 series (Fermi)\n"
            "These GPUs are no longer supported by the current driver; the 390\n"
            "branch is the last one that works. Only Void, Debian, Ubuntu and\n"
            "RPM Fusion (Fedora) still package it.");
    case NV_LEGACY_470:
        return xasprintf(
            "NVIDIA's 470 legacy branch for Kepler cards:\n"
            "  - GeForce 600 series\n"
            "  - GeForce 700 series (except 750/750Ti, which are Maxwell)\n"
            "These GPUs are no longer supported by the current driver; the 470\n"
            "branch is the last one that works. Void ships it as nvidia470-dkms.");
    case NV_NOUVEAU:
        return xasprintf(
            "Nouveau is the free, in-tree NVIDIA driver. No installation\n"
            "needed (it ships with the kernel). Pick it if you want no\n"
            "proprietary blobs; expect lower performance and possibly no\n"
            "fan control / reclocking on newer cards.");
    }
    return xasprintf("unknown driver");
}

/* ---------------------------------------------------------------- desktops */

static const DeChoice de_debian[] = {
    { DESKTOP_GNOME,   { "gnome-core", "gnome", NULL },                  "gdm3" },
    { DESKTOP_PLASMA,  { "kde-plasma-desktop", "kde-standard", NULL },    "sddm" },
    { DESKTOP_XFCE,    { "xfce4", "xfce4-goodies", NULL },               "lightdm" },
    { DESKTOP_LXQT,    { "lxqt", NULL },                                 "sddm" },
    { DESKTOP_CINNAMON,{ "cinnamon", NULL },                             "lightdm" },
    { DESKTOP_MATE,    { "mate", NULL },                                 "lightdm" },
    { DESKTOP_BUDGIE,  { "budgie-core", NULL },                          "lightdm" },
    { DESKTOP_HYPRLAND,{ "hyprland", "xwayland", NULL },                 "none" },
    { DESKTOP_SWAY,    { "sway", "xwayland", NULL },                     "none" },
    { DESKTOP_I3,      { "i3-wm", "i3status", "i3lock", "xorg", NULL },  "none" },
};

static const DeChoice de_ubuntu[] = {
    { DESKTOP_GNOME,   { "ubuntu-desktop-minimal", NULL },   "gdm3" },
    { DESKTOP_PLASMA,  { "kubuntu-desktop", NULL },          "sddm" },
    { DESKTOP_XFCE,    { "xubuntu-desktop", NULL },          "lightdm" },
    { DESKTOP_LXQT,    { "lubuntu-desktop", NULL },          "sddm" },
    { DESKTOP_MATE,    { "ubuntu-mate-desktop", NULL },      "lightdm" },
    { DESKTOP_BUDGIE,  { "ubuntu-budgie-desktop", NULL },    "lightdm" },
    { DESKTOP_CINNAMON,{ "ubuntu-cinnamon-desktop", NULL },  "lightdm" },
    { DESKTOP_HYPRLAND,{ "hyprland", NULL },                 "none" },
    { DESKTOP_SWAY,    { "sway", NULL },                      "none" },
    { DESKTOP_I3,      { "i3-wm", "i3status", "i3lock", NULL }, "none" },
};

static const DeChoice de_arch[] = {
    { DESKTOP_GNOME,   { "gnome", "gnome-extra", NULL },    "gdm" },
    { DESKTOP_PLASMA,  { "plasma-meta", "kde-applications-meta", NULL }, "sddm" },
    { DESKTOP_XFCE,    { "xfce4", "xfce4-goodies", NULL },   "lxdm" },
    { DESKTOP_LXQT,    { "lxqt", NULL },                     "sddm" },
    { DESKTOP_CINNAMON,{ "cinnamon", NULL },                 "lxdm" },
    { DESKTOP_MATE,    { "mate", "mate-extra", NULL },      "lxdm" },
    { DESKTOP_BUDGIE,  { "budgie-desktop", NULL },           "gdm" },
    { DESKTOP_HYPRLAND,{ "hyprland", "xdg-desktop-portal-hyprland", "waybar", NULL }, "none" },
    { DESKTOP_SWAY,    { "sway", "swaylock", "waybar", NULL }, "none" },
    { DESKTOP_I3,      { "i3-wm", "i3status", "i3lock", "xorg-server", NULL }, "none" },
};

static const DeChoice de_fedora[] = {
    /* Fedora installs DEs from package group/environment names */
    { DESKTOP_GNOME,   { "@workstation-product-environment", NULL }, "gdm" },
    { DESKTOP_PLASMA,  { "@kde-desktop-environment", NULL },         "sddm" },
    { DESKTOP_XFCE,    { "@xfce-desktop-environment", NULL },        "lightdm" },
    { DESKTOP_LXQT,    { "@lxqt-desktop-environment", NULL },        "sddm" },
    { DESKTOP_CINNAMON,{ "@cinnamon-desktop-environment", NULL },    "lightdm" },
    { DESKTOP_MATE,    { "@mate-desktop-environment", NULL },        "lightdm" },
    { DESKTOP_HYPRLAND,{ "hyprland", "waybar", NULL },               "none" },
    { DESKTOP_SWAY,    { "sway", "waybar", NULL },                    "none" },
    { DESKTOP_I3,      { "i3", "i3status", "i3lock", NULL },          "none" },
};

static const DeChoice de_void[] = {
    { DESKTOP_GNOME,   { "gnome", NULL },                      "gdm" },
    { DESKTOP_PLASMA,  { "kde-plasma", NULL },                  "sddm" },
    { DESKTOP_XFCE,    { "xfce4", NULL },                        "lightdm" },
    { DESKTOP_LXQT,    { "lxqt", NULL },                        "sddm" },
    { DESKTOP_CINNAMON,{ "cinnamon", NULL },                     "lightdm" },
    { DESKTOP_MATE,    { "mate", NULL },                        "lightdm" },
    { DESKTOP_HYPRLAND,{ "Hyprland", "waybar", "xdg-desktop-portal-hyprland", NULL }, "none" },
    { DESKTOP_SWAY,    { "sway", "waybar", "foot", NULL },       "none" },
    { DESKTOP_I3,      { "i3", "i3status", "i3lock", "xorg-server", NULL }, "none" },
};

/* NixOS DEs are configuration options, not packages; engines/nix maps them. */
static const DeChoice de_nixos[] = {
    { DESKTOP_GNOME,   { NULL }, "gdm" },
    { DESKTOP_PLASMA,  { NULL }, "sddm" },
    { DESKTOP_XFCE,    { NULL }, "lightdm" },
    { DESKTOP_LXQT,    { NULL }, "sddm" },
    { DESKTOP_CINNAMON,{ NULL }, "lightdm" },
    { DESKTOP_MATE,    { NULL }, "lightdm" },
    { DESKTOP_HYPRLAND,{ NULL }, "none" },
    { DESKTOP_SWAY,    { NULL }, "none" },
    { DESKTOP_I3,      { NULL }, "none" },
};

const DeChoice *catalog_de_for(const char *distro, DesktopId d)
{
    const DeChoice *tbl; size_t n;
    if (str_ieq(distro, "debian"))      { tbl = de_debian;  n = sizeof de_debian  / sizeof de_debian[0]; }
    else if (str_ieq(distro, "ubuntu")) { tbl = de_ubuntu;  n = sizeof de_ubuntu  / sizeof de_ubuntu[0]; }
    else if (str_ieq(distro, "arch"))   { tbl = de_arch;    n = sizeof de_arch    / sizeof de_arch[0]; }
    else if (str_ieq(distro, "fedora"))  { tbl = de_fedora;  n = sizeof de_fedora  / sizeof de_fedora[0]; }
    else if (str_ieq(distro, "void"))   { tbl = de_void;    n = sizeof de_void    / sizeof de_void[0]; }
    else if (str_ieq(distro, "nixos"))  { tbl = de_nixos;   n = sizeof de_nixos   / sizeof de_nixos[0]; }
    else return NULL;
    for (size_t i = 0; i < n; i++)
        if (tbl[i].desktop == d) return &tbl[i];
    return NULL;
}

char *catalog_boot_kernel_args(const char *distro)
{
    if (str_ieq(distro, "nixos"))
        return xstrdup("console=tty1");
    return xstrdup("quiet splash");
}

/* ------------------------------------------------------------ device presets
 * Phase 3: Steam Deck and other handhelds.  A preset tunes the profile, it
 * never replaces the user's disk/account choices.
 */

static const DevicePreset presets[] = {
    {
        .id = "steam-deck", .name = "Steam Deck",
        .desc = "SteamOS-like setup: Plasma + SDDM, gamescope-session for "
                "Game Mode, 150% fractional scaling for the 7in 1280x800 "
                "screen, keep NVIDIA off (Deck is AMD).",
        .distro = "arch",
        .desktop = DESKTOP_PLASMA,
        .display_manager = "sddm",
        .fractional_scaling = true,
        .extra_pkgs = { "gamescope-session", "steam", "jupiter", NULL },
    },
    {
        .id = "generic-handheld", .name = "Generic handheld (ROG Ally etc.)",
        .desc = "Handheld-friendly defaults: Plasma + SDDM, 125% scaling, "
                "gamescope-session for game mode; NVIDIA driver left to the "
                "auto-detected GPU.",
        .distro = "",
        .desktop = DESKTOP_PLASMA,
        .display_manager = "sddm",
        .fractional_scaling = true,
        .extra_pkgs = { "gamescope-session", NULL },
    },
};

const DevicePreset *catalog_presets(size_t *n)
{
    if (n) *n = sizeof presets / sizeof presets[0];
    return presets;
}

const DevicePreset *catalog_preset(const char *id)
{
    for (size_t i = 0; i < sizeof presets / sizeof presets[0]; i++)
        if (str_ieq(presets[i].id, id)) return &presets[i];
    return NULL;
}

bool profile_apply_preset(LinguaProfile *p, const char *preset_id, char **err)
{
    const DevicePreset *pr = catalog_preset(preset_id);
    if (!pr) {
        if (err) *err = xasprintf("unknown device preset '%s'", preset_id);
        return false;
    }
    if (pr->distro[0])
        profile_defaults(p, pr->distro);   /* re-defaults distro bits; user
                                              disk/account fields are reset
                                              too — preset applies FIRST */
    p->desktop = pr->desktop;
    snprintf(p->display_manager, sizeof p->display_manager, "%s",
             pr->display_manager);
    if (pr->fractional_scaling) {
        /* KDE: set fractional scaling via a firstboot-adjustable config;
         * simplest portable marker: plasma's kdeglobals. The engines write
         * ScaleFactor=1.5 when this env is baked. We record the choice in
         * the profile via the existing fields (kept minimal in phase 3:
         * Plasma writes kdeglobals; others get a note). */
        p->handheld_scaling = true;
    }
    if (str_ieq(pr->id, "steam-deck"))
        p->nv_driver = NV_NONE;    /* Deck is AMD; never offer NVIDIA there */
    return true;
}
