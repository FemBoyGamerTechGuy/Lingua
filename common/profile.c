/*
 * profile.c — JSON install profile: defaults, validation, round-trip.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "profile.h"
#include "lingua.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------- enum <-> text */

static const struct { PartMode m; const char *s; } part_modes[] = {
    { PART_MODE_GUIDED, "guided" }, { PART_MODE_SEMI, "semi" }, { PART_MODE_MANUAL, "manual" },
};
static const struct { FsType f; const char *s; } fs_types[] = {
    { FS_EXT4, "ext4" }, { FS_BTRFS, "btrfs" }, { FS_XFS, "xfs" }, { FS_F2FS, "f2fs" },
    { FS_VFAT, "vfat" }, { FS_SWAP, "swap" },
};
static const struct { Bootloader b; const char *s; } bootloaders[] = {
    { BOOTLOADER_GRUB, "grub" }, { BOOTLOADER_LIMINE, "limine" },
    { BOOTLOADER_SYSTEMD_BOOT, "systemd-boot" }, { BOOTLOADER_EFISTUB, "efistub" },
};
static const struct { NvDriver d; const char *s; } nv_drivers[] = {
    { NV_NONE, "none" }, { NV_PROPRIETARY, "proprietary" }, { NV_OPEN, "open" },
    { NV_LEGACY_390, "legacy-390" }, { NV_LEGACY_470, "legacy-470" },
    { NV_NOUVEAU, "nouveau" },
};
static const struct { DesktopId d; const char *s; const char *human; } desktops[] = {
    { DESKTOP_NONE, "none", "No desktop (console only)" },
    { DESKTOP_GNOME, "gnome", "GNOME" },
    { DESKTOP_PLASMA, "plasma", "KDE Plasma" },
    { DESKTOP_XFCE, "xfce", "Xfce" },
    { DESKTOP_LXQT, "lxqt", "LXQt" },
    { DESKTOP_CINNAMON, "cinnamon", "Cinnamon" },
    { DESKTOP_MATE, "mate", "MATE" },
    { DESKTOP_BUDGIE, "budgie", "Budgie" },
    { DESKTOP_HYPRLAND, "hyprland", "Hyprland (Wayland)" },
    { DESKTOP_SWAY, "sway", "Sway (Wayland)" },
    { DESKTOP_I3, "i3", "i3 (X11 tiling)" },
};

const char *part_mode_str(PartMode m)
{
    for (size_t i = 0; i < sizeof part_modes / sizeof part_modes[0]; i++)
        if (part_modes[i].m == m) return part_modes[i].s;
    return "guided";
}

bool part_mode_from(const char *s, PartMode *out)
{
    for (size_t i = 0; i < sizeof part_modes / sizeof part_modes[0]; i++)
        if (str_ieq(s, part_modes[i].s)) { *out = part_modes[i].m; return true; }
    return false;
}

const char *fs_str(FsType f)
{
    for (size_t i = 0; i < sizeof fs_types / sizeof fs_types[0]; i++)
        if (fs_types[i].f == f) return fs_types[i].s;
    return "ext4";
}

bool fs_from(const char *s, FsType *out)
{
    for (size_t i = 0; i < sizeof fs_types / sizeof fs_types[0]; i++)
        if (str_ieq(s, fs_types[i].s)) { *out = fs_types[i].f; return true; }
    return false;
}

const char *bootloader_str(Bootloader b)
{
    for (size_t i = 0; i < sizeof bootloaders / sizeof bootloaders[0]; i++)
        if (bootloaders[i].b == b) return bootloaders[i].s;
    return "grub";
}

bool bootloader_from(const char *s, Bootloader *out)
{
    for (size_t i = 0; i < sizeof bootloaders / sizeof bootloaders[0]; i++)
        if (str_ieq(s, bootloaders[i].s)) { *out = bootloaders[i].b; return true; }
    return false;
}

const char *esc_tool_str(EscTool t)
{
    switch (t) {
    case ESC_SUDO: return "sudo";
    case ESC_DOAS: return "doas";
    default:       return "none";
    }
}

const char *nv_driver_str(NvDriver d)
{
    for (size_t i = 0; i < sizeof nv_drivers / sizeof nv_drivers[0]; i++)
        if (nv_drivers[i].d == d) return nv_drivers[i].s;
    return "none";
}

bool nv_driver_from(const char *s, NvDriver *out)
{
    for (size_t i = 0; i < sizeof nv_drivers / sizeof nv_drivers[0]; i++)
        if (str_ieq(s, nv_drivers[i].s)) { *out = nv_drivers[i].d; return true; }
    return false;
}

const char *desktop_str(DesktopId d)
{
    for (size_t i = 0; i < sizeof desktops / sizeof desktops[0]; i++)
        if (desktops[i].d == d) return desktops[i].s;
    return "none";
}

bool desktop_from(const char *s, DesktopId *out)
{
    for (size_t i = 0; i < sizeof desktops / sizeof desktops[0]; i++)
        if (str_ieq(s, desktops[i].s)) { *out = desktops[i].d; return true; }
    return false;
}

const char *desktop_human(DesktopId d)
{
    for (size_t i = 0; i < sizeof desktops / sizeof desktops[0]; i++)
        if (desktops[i].d == d) return desktops[i].human;
    return "No desktop";
}

const char *nv_driver_human(NvDriver d)
{
    switch (d) {
    case NV_NONE:      return "No NVIDIA driver";
    case NV_PROPRIETARY: return "NVIDIA proprietary (closed kernel module)";
    case NV_OPEN:      return "NVIDIA open kernel module";
    case NV_LEGACY_390: return "NVIDIA 390 legacy (GeForce 400/500)";
    case NV_LEGACY_470: return "NVIDIA 470 legacy (GeForce 600/700)";
    case NV_NOUVEAU:   return "Nouveau (open source, in-tree)";
    }
    return "?";
}

/* ------------------------------------------------------------ defaults */

void profile_defaults(LinguaProfile *p, const char *distro)
{
    memset(p, 0, sizeof *p);
    snprintf(p->schema, sizeof p->schema, "%s", LINGUA_SCHEMA_VER);
    snprintf(p->distro, sizeof p->distro, "%s", distro ? distro : "debian");
    snprintf(p->arch, sizeof p->arch, "%s", "x86_64");
    snprintf(p->kernel, sizeof p->kernel, "%s", "distro");
    snprintf(p->language, sizeof p->language, "%s", "en");
    snprintf(p->locale, sizeof p->locale, "%s", "en_US.UTF-8");
    snprintf(p->timezone, sizeof p->timezone, "%s", "UTC");
    snprintf(p->keymap, sizeof p->keymap, "%s", "us");
    snprintf(p->username, sizeof p->username, "%s", "user");
    snprintf(p->hostname, sizeof p->hostname, "%s", "lingua-host");

    p->part_mode = PART_MODE_GUIDED;
    p->target_disk[0] = '\0';
    p->swap_enabled = true;
    p->swap_mib = 4096;
    p->bootloader = BOOTLOADER_GRUB;
    p->desktop = DESKTOP_GNOME;
    snprintf(p->display_manager, sizeof p->display_manager, "%s", "gdm");
    p->nv_driver = NV_NONE;
    p->nv_modeset = true;
    p->install_firmware_updates = true;
    /* privilege escalation: NO tool, NO privileges, password required —
     * the safest defaults; anything else is the user's explicit choice */
    p->esc_tool = ESC_NONE;
    p->user_privileged = false;
    p->esc_passwordless = false;

    /* Distro-aware defaults */
    if (str_ieq(p->distro, "arch")) {
        snprintf(p->release, sizeof p->release, "%s", "rolling");
        p->desktop = DESKTOP_PLASMA;    /* Arch users lean Plasma; user picks */
        snprintf(p->display_manager, sizeof p->display_manager, "%s", "sddm");
    } else if (str_ieq(p->distro, "fedora")) {
        snprintf(p->release, sizeof p->release, "%s", "45");
        p->desktop = DESKTOP_GNOME;
        snprintf(p->display_manager, sizeof p->display_manager, "%s", "gdm");
    } else if (str_ieq(p->distro, "void")) {
        snprintf(p->release, sizeof p->release, "%s", "rolling");
        p->desktop = DESKTOP_GNOME;
        snprintf(p->display_manager, sizeof p->display_manager, "%s", "gdm");
    } else if (str_ieq(p->distro, "nixos")) {
        snprintf(p->release, sizeof p->release, "%s", "26.11");
        p->desktop = DESKTOP_NONE;    /* NixOS: config.nix is explicit anyway */
        snprintf(p->display_manager, sizeof p->display_manager, "%s", "none");
    } else if (str_ieq(p->distro, "ubuntu")) {
        snprintf(p->release, sizeof p->release, "%s", "26.04");
        p->desktop = DESKTOP_GNOME;
    } else {                            /* debian */
        snprintf(p->release, sizeof p->release, "%s", "trixie");
        p->desktop = DESKTOP_GNOME;
    }
}

/* ------------------------------------------------------------ validation */

char *profile_validate(const LinguaProfile *p, bool uefi_firmware)
{
    if (!str_ieq(p->schema, "1"))
        return xasprintf("profile schema '%s' not supported (expected \"1\")", p->schema);

    if (!p->distro[0])
        return xasprintf("missing distro");

    static const char *known[] = { "debian", "ubuntu", "arch", "fedora", "void", "nixos" };
    bool ok = false;
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (str_ieq(p->distro, known[i])) ok = true;
    if (!ok) return xasprintf("unknown distro '%s'", p->distro);

    if (!p->username[0])
        return xasprintf("missing username");
    for (const char *c = p->username; *c; c++) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
              *c == '-' || *c == '_' || *c == '.'))
            return xasprintf("username '%s' contains characters not allowed by useradd", p->username);
    }
    if (str_ieq(p->username, "root"))
        return xasprintf("username cannot be 'root'");

    if (!p->password_hash[0] && !p->set_root_password)
        return xasprintf("no user password and no root password set");

    if (!p->target_disk[0] || !str_starts_with(p->target_disk, "/dev/"))
        return xasprintf("target disk '%s' is not a /dev/ block device", p->target_disk);

    /* Bootloader rules */
    if (!uefi_firmware && (p->bootloader == BOOTLOADER_SYSTEMD_BOOT ||
                           p->bootloader == BOOTLOADER_EFISTUB))
        return xasprintf("bootloader '%s' requires UEFI firmware; BIOS (MBR) systems support GRUB or Limine only",
                         bootloader_str(p->bootloader));

    /* Partition sanity */
    if (p->part_mode == PART_MODE_MANUAL && p->n_parts == 0)
        return xasprintf("manual partitioning selected but no partitions given");

    if (uefi_firmware) {
        bool has_esp = false;
        for (size_t i = 0; i < p->n_parts; i++)
            if (p->parts[i].fs == FS_VFAT && str_ieq(p->parts[i].mountpoint, "/boot/efi"))
                has_esp = true;
        if (p->part_mode == PART_MODE_MANUAL && !has_esp)
            return xasprintf("UEFI install needs a FAT32 ESP mounted at /boot/efi");
    } else {
        bool has_root = false;
        for (size_t i = 0; i < p->n_parts; i++)
            if (str_ieq(p->parts[i].mountpoint, "/"))
                has_root = true;
        if (p->part_mode == PART_MODE_MANUAL && !has_root)
            return xasprintf("no root (/) partition in manual layout");
    }

    bool root_anywhere = false;
    for (size_t i = 0; i < p->n_parts; i++)
        if (str_ieq(p->parts[i].mountpoint, "/")) root_anywhere = true;
    if ((p->part_mode == PART_MODE_MANUAL) && !root_anywhere)
        return xasprintf("manual layout has no root partition");

    if (p->n_parts > 0 && p->n_parts <= 16) {
        int roots = 0, swaps = 0, esps = 0, homes = 0;
        for (size_t i = 0; i < p->n_parts; i++) {
            if (str_ieq(p->parts[i].mountpoint, "/")) roots++;
            if (str_ieq(p->parts[i].mountpoint, "/home")) homes++;
            if (p->parts[i].fs == FS_SWAP) swaps++;
            if (p->parts[i].fs == FS_VFAT && str_ieq(p->parts[i].mountpoint, "/boot/efi")) esps++;
            if (p->parts[i].fs == FS_VFAT && !str_ieq(p->parts[i].mountpoint, "/boot/efi") &&
                p->parts[i].mountpoint[0] != '\0')
                return xasprintf("vfat partition '%s' is only supported at /boot/efi in phase 1",
                                 p->parts[i].mountpoint);
        }
        if (roots > 1) return xasprintf("more than one root partition");
        if (swaps > 1) return xasprintf("more than one swap partition");
        if (esps > 1)  return xasprintf("more than one ESP");
        if (homes > 1) return xasprintf("more than one /home partition");
        if (p->separate_home && p->part_mode == PART_MODE_MANUAL && homes == 0)
            return xasprintf("separateHome selected but the manual layout has no /home partition");
        if (p->separate_home && p->part_mode != PART_MODE_MANUAL && homes > 0)
            return xasprintf("separateHome is automatic in guided mode; remove the manual /home partition or switch to manual");
    }

    /* Storage-stacking rules (LUKS / LVM / btrfs subvolumes) */
    if (p->encrypt && !p->luks_pass_set && p->part_mode != PART_MODE_MANUAL)
        return xasprintf("LUKS encryption selected but no passphrase provided");
    if (p->use_lvm && p->btrfs_subvols)
        return xasprintf("LVM and btrfs subvolume layouts are mutually exclusive");
    if (p->btrfs_subvols) {
        for (size_t i = 0; i < p->n_parts; i++) {
            if (str_ieq(p->parts[i].mountpoint, "/") && p->parts[i].fs != FS_BTRFS &&
                p->part_mode == PART_MODE_MANUAL)
                return xasprintf("btrfsSubvols needs the root filesystem to be btrfs");
        }
    }

    /* NVIDIA rules */
    if (p->nv_driver == NV_OPEN && !p->nv_modeset)
        return xasprintf("the NVIDIA open kernel module requires KMS (modeset); enable nv_modeset");
    if ((p->nv_driver == NV_PROPRIETARY || p->nv_driver == NV_OPEN) &&
        !p->repo_nonfree)
        return xasprintf("NVIDIA %s driver selected but non-free repository not enabled "
                        "(enable repo_nonfree; see the (i) info button next to it)",
                        nv_driver_str(p->nv_driver));
    if (p->nv_driver == NV_LEGACY_390 && !str_ieq(p->distro, "void") &&
        !str_ieq(p->distro, "debian") && !str_ieq(p->distro, "ubuntu"))
        return xasprintf("NVIDIA 390 legacy driver is only offered on Void, Debian and Ubuntu");

    /* Privilege escalation rules (phase 4) */
    if (p->esc_tool == ESC_NONE && (p->user_privileged || p->esc_passwordless))
        return xasprintf("privilege.escalation tool is 'none' but the user is marked "
                        "privileged/passwordless — pick sudo or doas first");
    if (p->esc_passwordless && !p->user_privileged)
        return xasprintf("passwordless escalation requires the user to be privileged");
    if (p->esc_tool == ESC_DOAS && p->esc_passwordless && str_ieq(p->distro, "debian"))
        return xasprintf("passwordless doas on Debian uses 'nopass' — supported, but "
                        "double-check: this grants the user root without any password");

    /* Display manager sanity */
    if (p->desktop == DESKTOP_NONE && !str_ieq(p->display_manager, "none"))
        return xasprintf("display manager set to '%s' but no desktop selected", p->display_manager);

    return NULL;
}

/* ------------------------------------------------------------ JSON I/O */

static JValue *parts_to_json(const LinguaProfile *p)
{
    JValue *a = json_new_array();
    for (size_t i = 0; i < p->n_parts; i++) {
        const PartSpec *s = &p->parts[i];
        JValue *o = json_new_object();
        json_obj_set_num(o, "number", s->number);
        json_obj_set_str(o, "fs", fs_str(s->fs));
        json_obj_set_str(o, "mount", s->mountpoint);
        json_obj_set_num(o, "sizeMiB", (double)s->size_mib);
        if (s->label[0]) json_obj_set_str(o, "label", s->label);
        json_arr_push(a, o);
    }
    return a;
}

static void parts_from_json(LinguaProfile *p, const JValue *a, char **err)
{
    p->n_parts = 0;
    if (!a || a->type != JV_ARRAY) {
        if (err) *err = xasprintf("\"partitions\" must be an array");
        return;
    }
    for (size_t i = 0; i < a->n && i < 16; i++) {
        const JValue *o = a->items[i];
        PartSpec s;
        memset(&s, 0, sizeof s);
        s.number = (int)json_obj_get_num(o, "number", (double)(i + 1));
        FsType f;
        const char *fs = json_obj_get_str(o, "fs", "ext4");
        if (!fs_from(fs, &f)) { if (err) *err = xasprintf("bad fs '%s'", fs); return; }
        s.fs = f;
        snprintf(s.mountpoint, sizeof s.mountpoint, "%s", json_obj_get_str(o, "mount", ""));
        s.size_mib = (uint64_t)json_obj_get_num(o, "sizeMiB", 0);
        snprintf(s.label, sizeof s.label, "%s", json_obj_get_str(o, "label", ""));
        p->parts[p->n_parts++] = s;
    }
}

JValue *profile_to_json(const LinguaProfile *p)
{
    JValue *j = json_new_object();
    json_obj_set_str(j, "schema", p->schema);
    json_obj_set_str(j, "distro", p->distro);
    json_obj_set_str(j, "release", p->release);
    json_obj_set_str(j, "arch", p->arch);
    json_obj_set_str(j, "kernel", p->kernel);
    json_obj_set_str(j, "mirror", p->mirror);

    JValue *loc = json_new_object();
    json_obj_set_str(loc, "language", p->language);
    json_obj_set_str(loc, "locale", p->locale);
    json_obj_set_str(loc, "timezone", p->timezone);
    json_obj_set_str(loc, "country", p->country_code);
    json_obj_set_str(loc, "keymap", p->keymap);
    json_obj_set(j, "locale", loc);

    JValue *acct = json_new_object();
    json_obj_set_str(acct, "username", p->username);
    json_obj_set_str(acct, "fullname", p->fullname);
    json_obj_set_str(acct, "password", p->password_hash);       /* hash */
    json_obj_set_bool(acct, "setRootPassword", p->set_root_password);
    if (p->set_root_password) json_obj_set_str(acct, "rootPassword", p->root_password_hash);
    json_obj_set_bool(acct, "autologin", p->autologin);
    json_obj_set(j, "account", acct);

    JValue *st = json_new_object();
    json_obj_set_str(st, "mode", part_mode_str(p->part_mode));
    json_obj_set_str(st, "disk", p->target_disk);
    json_obj_set_bool(st, "luks", p->encrypt);
    /* NOTE: the LUKS passphrase is deliberately NOT serialized here.
     * It travels over the (root-owned) socket only; an exported profile
     * keeps luks: true and the operator re-enters the passphrase when
     * applying it. See docs/JSON-SPEC.md. */
    json_obj_set_bool(st, "lvm", p->use_lvm);
    json_obj_set_bool(st, "btrfsSubvols", p->btrfs_subvols);
    json_obj_set_bool(st, "separateHome", p->separate_home);
    json_obj_set_bool(st, "swapEnabled", p->swap_enabled);
    json_obj_set_num(st, "swapMiB", (double)p->swap_mib);
    json_obj_set(st, "partitions", parts_to_json(p));
    json_obj_set(j, "storage", st);

    JValue *net = json_new_object();
    json_obj_set_str(net, "wifiSsid", p->wifi_ssid);
    json_obj_set_bool(net, "wifiHidden", p->wifi_hidden);
    json_obj_set(j, "network", net);

    JValue *repo = json_new_object();
    json_obj_set_bool(repo, "nonfree", p->repo_nonfree);
    json_obj_set_bool(repo, "extras", p->repo_extras);
    json_obj_set_bool(repo, "multilib", p->repo_multilib);
    json_obj_set_bool(repo, "testing", p->repo_testing);
    json_obj_set(j, "repos", repo);

    JValue *nv = json_new_object();
    json_obj_set_str(nv, "driver", nv_driver_str(p->nv_driver));
    json_obj_set_bool(nv, "modeset", p->nv_modeset);
    json_obj_set_bool(nv, "openReadonly", p->nv_open_readonly);
    json_obj_set(j, "nvidia", nv);

    JValue *de = json_new_object();
    json_obj_set_str(de, "desktop", desktop_str(p->desktop));
    json_obj_set_str(de, "displayManager", p->display_manager);
    json_obj_set(j, "desktop", de);

    JValue *bl = json_new_object();
    json_obj_set_str(bl, "bootloader", bootloader_str(p->bootloader));
    json_obj_set_bool(bl, "firmwareUpdates", p->install_firmware_updates);
    json_obj_set(j, "boot", bl);

    JValue *misc = json_new_object();
    json_obj_set_str(misc, "hostname", p->hostname);
    json_obj_set_bool(misc, "ssh", p->ssh_enabled);
    json_obj_set_bool(misc, "handheldScaling", p->handheld_scaling);
    json_obj_set_str(misc, "devicePreset", p->device_preset);
    json_obj_set(j, "misc", misc);

    JValue *pr = json_new_object();
    json_obj_set_str(pr, "tool", esc_tool_str(p->esc_tool));
    json_obj_set_bool(pr, "privilegedUser", p->user_privileged);
    json_obj_set_bool(pr, "passwordless", p->esc_passwordless);
    json_obj_set(j, "privilege", pr);

    return j;
}

bool profile_from_json(LinguaProfile *p, const JValue *j, char **err)
{
    if (!j || j->type != JV_OBJECT) {
        if (err) *err = xasprintf("profile root must be a JSON object");
        return false;
    }

    /* Start from defaults so missing fields never stay garbage */
    const char *distro = json_obj_get_str(j, "distro", "debian");
    profile_defaults(p, distro);

    snprintf(p->schema, sizeof p->schema, "%s", json_obj_get_str(j, "schema", LINGUA_SCHEMA_VER));
    snprintf(p->release, sizeof p->release, "%s", json_obj_get_str(j, "release", p->release));
    snprintf(p->arch, sizeof p->arch, "%s", json_obj_get_str(j, "arch", p->arch));
    snprintf(p->kernel, sizeof p->kernel, "%s", json_obj_get_str(j, "kernel", p->kernel));
    snprintf(p->mirror, sizeof p->mirror, "%s", json_obj_get_str(j, "mirror", ""));

    const JValue *loc = json_obj_get(j, "locale");
    snprintf(p->language, sizeof p->language, "%s", json_obj_get_str(loc, "language", p->language));
    snprintf(p->locale, sizeof p->locale, "%s", json_obj_get_str(loc, "locale", p->locale));
    snprintf(p->timezone, sizeof p->timezone, "%s", json_obj_get_str(loc, "timezone", p->timezone));
    snprintf(p->country_code, sizeof p->country_code, "%s", json_obj_get_str(loc, "country", p->country_code));
    snprintf(p->keymap, sizeof p->keymap, "%s", json_obj_get_str(loc, "keymap", p->keymap));

    const JValue *acct = json_obj_get(j, "account");
    snprintf(p->username, sizeof p->username, "%s", json_obj_get_str(acct, "username", p->username));
    snprintf(p->fullname, sizeof p->fullname, "%s", json_obj_get_str(acct, "fullname", p->fullname));
    snprintf(p->password_hash, sizeof p->password_hash, "%s", json_obj_get_str(acct, "password", ""));
    p->set_root_password = json_obj_get_bool(acct, "setRootPassword", false);
    snprintf(p->root_password_hash, sizeof p->root_password_hash,
             "%s", json_obj_get_str(acct, "rootPassword", ""));
    p->autologin = json_obj_get_bool(acct, "autologin", false);

    const JValue *st = json_obj_get(j, "storage");
    const char *mode = json_obj_get_str(st, "mode", "guided");
    if (!part_mode_from(mode, &p->part_mode)) {
        if (err) *err = xasprintf("bad storage mode '%s'", mode);
        return false;
    }
    snprintf(p->target_disk, sizeof p->target_disk, "%s", json_obj_get_str(st, "disk", ""));
    p->encrypt = json_obj_get_bool(st, "luks", false);
    p->use_lvm = json_obj_get_bool(st, "lvm", false);
    p->btrfs_subvols = json_obj_get_bool(st, "btrfsSubvols", false);
    p->separate_home = json_obj_get_bool(st, "separateHome", false);
    p->swap_enabled = json_obj_get_bool(st, "swapEnabled", true);
    p->swap_mib = (uint64_t)json_obj_get_num(st, "swapMiB", 4096);
    /* passphrase may arrive on the wire (socket) but never from a file */
    memset(p->luks_passphrase, 0, sizeof p->luks_passphrase);
    p->luks_pass_set = false;
    char *perr = NULL;
    parts_from_json(p, json_obj_get(st, "partitions"), &perr);
    if (perr) { if (err) *err = perr; return false; }

    const JValue *net = json_obj_get(j, "network");
    snprintf(p->wifi_ssid, sizeof p->wifi_ssid, "%s", json_obj_get_str(net, "wifiSsid", ""));
    p->wifi_hidden = json_obj_get_bool(net, "wifiHidden", false);

    const JValue *repo = json_obj_get(j, "repos");
    p->repo_nonfree = json_obj_get_bool(repo, "nonfree", false);
    p->repo_extras = json_obj_get_bool(repo, "extras", false);
    p->repo_multilib = json_obj_get_bool(repo, "multilib", false);
    p->repo_testing = json_obj_get_bool(repo, "testing", false);

    const JValue *nv = json_obj_get(j, "nvidia");
    const char *drv = json_obj_get_str(nv, "driver", "none");
    if (!nv_driver_from(drv, &p->nv_driver)) {
        if (err) *err = xasprintf("bad nvidia driver '%s'", drv);
        return false;
    }
    p->nv_modeset = json_obj_get_bool(nv, "modeset", true);
    p->nv_open_readonly = json_obj_get_bool(nv, "openReadonly", p->nv_driver == NV_OPEN);

    const JValue *de = json_obj_get(j, "desktop");
    const char *ds = json_obj_get_str(de, "desktop", "none");
    if (!desktop_from(ds, &p->desktop)) {
        if (err) *err = xasprintf("bad desktop '%s'", ds);
        return false;
    }
    snprintf(p->display_manager, sizeof p->display_manager,
             "%s", json_obj_get_str(de, "displayManager",
                                    p->desktop == DESKTOP_NONE ? "none" : "gdm"));

    const JValue *bl = json_obj_get(j, "boot");
    const char *bs = json_obj_get_str(bl, "bootloader", "grub");
    if (!bootloader_from(bs, &p->bootloader)) {
        if (err) *err = xasprintf("bad bootloader '%s'", bs);
        return false;
    }
    p->install_firmware_updates = json_obj_get_bool(bl, "firmwareUpdates", true);

    const JValue *misc = json_obj_get(j, "misc");
    snprintf(p->hostname, sizeof p->hostname, "%s", json_obj_get_str(misc, "hostname", "lingua-host"));
    p->ssh_enabled = json_obj_get_bool(misc, "ssh", false);
    p->handheld_scaling = json_obj_get_bool(misc, "handheldScaling", false);
    snprintf(p->device_preset, sizeof p->device_preset, "%s",
             json_obj_get_str(misc, "devicePreset", ""));

    /* privilege escalation (phase 4) — absent section = safe defaults */
    const JValue *priv = json_obj_get(j, "privilege");
    const char *tool = priv ? json_obj_get_str(priv, "tool", "none") : "none";
    if (str_ieq(tool, "sudo"))      p->esc_tool = ESC_SUDO;
    else if (str_ieq(tool, "doas")) p->esc_tool = ESC_DOAS;
    else                            p->esc_tool = ESC_NONE;
    p->user_privileged = priv ? json_obj_get_bool(priv, "privilegedUser", false) : false;
    p->esc_passwordless = priv ? json_obj_get_bool(priv, "passwordless", false) : false;

    return true;
}

bool profile_load_file(LinguaProfile *p, const char *path, char **err)
{
    size_t len = 0;
    char *text = read_file_all(path, &len);
    if (!text) {
        if (err) *err = xasprintf("cannot read '%s'", path);
        return false;
    }
    const char *jerr = NULL;
    JValue *j = json_parse(text, &jerr);
    free(text);
    if (!j) {
        if (err) *err = xasprintf("JSON error in '%s': %s", path, jerr);
        return false;
    }
    bool ok = profile_from_json(p, j, err);
    json_free(j);
    return ok;
}

bool profile_save_file(const LinguaProfile *p, const char *path, char **err)
{
    JValue *j = profile_to_json(p);
    char *text = json_write(j, true);
    json_free(j);
    bool ok = write_file_atomic(path, text, strlen(text)) == 0;
    if (!ok && err) *err = xasprintf("cannot write '%s'", path);
    free(text);
    return ok;
}
