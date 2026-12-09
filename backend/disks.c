/*
 * disks.c — block device detection + partition planning/apply.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "disks.h"
#include "lingua.h"
#include "log.h"
#include "proc.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

/* ------------------------------------------------------------ detection */

static uint64_t read_u64(const char *path)
{
    char *s = read_file_all(path, NULL);
    if (!s) return 0;
    uint64_t v = strtoull(str_trim(s), NULL, 10);
    free(s);
    return v;
}

void disks_scan(DiskList *out)
{
    memset(out, 0, sizeof *out);
    DIR *d = opendir("/sys/block");
    if (!d) return;

    /* The medium we booted from (e.g. /dev/sr0 or the USB stick) must be excluded */
    char *live_from = read_file_all("/run/lingua-live-device", NULL);
    if (live_from) str_trim(live_from);

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        /* skip loop devices, RAM disks, zram */
        if (str_starts_with(e->d_name, "loop") || str_starts_with(e->d_name, "ram") ||
            str_starts_with(e->d_name, "zram") || str_starts_with(e->d_name, "dm-"))
            continue;

        char *sys = xasprintf("/sys/block/%s", e->d_name);
        char *dev = xasprintf("/dev/%s", e->d_name);
        if (!path_exists(dev)) { free(sys); free(dev); continue; }

        /* Skip non-disk devices (sr0 = CD) unless it's the live medium */
        bool is_cdrom = str_starts_with(e->d_name, "sr") || str_starts_with(e->d_name, "scd");
        if (is_cdrom) { free(sys); free(dev); continue; }

        Disk disk;
        memset(&disk, 0, sizeof disk);
        snprintf(disk.path, sizeof disk.path, "%s", dev);
        char *size_path = xasprintf("/sys/block/%s/size", e->d_name);
        disk.size_bytes = read_u64(size_path) * 512;   /* kernel reports 512-byte sectors */
        free(size_path);
        char *mpath = xasprintf("/sys/block/%s/device/model", e->d_name);
        char *model = read_file_all(mpath, NULL);
        free(mpath);
        if (model) { str_trim(model); snprintf(disk.model, sizeof disk.model, "%s", model); free(model); }
        else snprintf(disk.model, sizeof disk.model, "%s", "(unknown)");

        char *rpath = xasprintf("/sys/block/%s/removable", e->d_name);
        disk.removable = read_u64(rpath) == 1;
        free(rpath);

        /* partitions present? */
        DIR *pd = opendir(sys);
        if (pd) {
            struct dirent *pe;
            while ((pe = readdir(pd)) != NULL) {
                if (pe->d_name[0] == '.') continue;
                char *pp = xasprintf("%s/%s", sys, pe->d_name);
                if (is_dir(pp)) { disk.has_partitions = true; free(pp); break; }
                free(pp);
            }
            closedir(pd);
        }

        /* exclude the installer's own boot medium */
        if (live_from && str_ieq(live_from, dev)) disk.is_installer_medium = true;

        if (out->n < LINGUA_MAX_DISKS) out->disks[out->n++] = disk;
        free(sys); free(dev);
    }
    closedir(d);
    free(live_from);
}

const Disk *disks_find(const DiskList *l, const char *path)
{
    for (size_t i = 0; i < l->n; i++)
        if (str_ieq(l->disks[i].path, path)) return &l->disks[i];
    return NULL;
}

bool disks_greater_than_min(const Disk *d, uint64_t min_mib)
{
    return d->size_bytes >= min_mib * 1024ULL * 1024ULL;
}

char *disks_part_dev(const char *disk, int number)
{
    /* nvme0n1 -> nvme0n1p1 */
    if (strstr(disk, "nvme") || strstr(disk, "mmcblk"))
        return xasprintf("%sp%d", disk, number);
    return xasprintf("%s%d", disk, number);
}

bool disks_is_esp(const PartSpec *ps)
{
    return ps->fs == FS_VFAT && str_ieq(ps->mountpoint, "/boot/efi");
}

/* ------------------------------------------------------------ planning */

bool disks_plan_guided(const Disk *d, bool uefi, LinguaProfile *p, char **err)
{
    uint64_t disk_mib = d->size_bytes / (1024ULL * 1024ULL);
    uint64_t esp_mib = 512;
    uint64_t swap_mib = p->swap_enabled ? p->swap_mib : 0;
    uint64_t root_min = 8192;
    uint64_t home_mib = 0;
    if (p->separate_home)
        home_mib = disk_mib / 5;        /* 20% of the disk for /home */
    if (p->separate_home && home_mib < 4096)
        home_mib = 4096;                 /* keep /home usable at small disks */

    if (uefi && disk_mib < esp_mib + root_min + swap_mib + home_mib) {
        *err = xasprintf("disk %s (%llu MiB) too small for a UEFI install (need >= %llu MiB)",
                         d->path, (unsigned long long)disk_mib,
                         (unsigned long long)(esp_mib + root_min + swap_mib + home_mib));
        return false;
    }
    if (!uefi && disk_mib < root_min + swap_mib + home_mib) {
        *err = xasprintf("disk %s (%llu MiB) too small (need >= %llu MiB)",
                         d->path, (unsigned long long)disk_mib,
                         (unsigned long long)(root_min + swap_mib + home_mib));
        return false;
    }

    p->n_parts = 0;
    PartSpec *parts = p->parts;

    size_t i = 0;
    if (uefi) {
        PartSpec *esp = &parts[i++];
        memset(esp, 0, sizeof *esp);
        esp->fs = FS_VFAT;
        snprintf(esp->mountpoint, sizeof esp->mountpoint, "/boot/efi");
        esp->size_mib = esp_mib;
        snprintf(esp->label, sizeof esp->label, "ESP");
        p->n_parts++;
    }
    /* The LVM/LUKS/btrfs stack collapses everything except the ESP into one
     * big "system" partition (planned by disks_plan_stack): root(+home) live
     * inside LUKS/LVM or as btrfs subvolumes on it. Swap becomes an LV when
     * LVM is on; a swap partition otherwise. */
    if (p->use_lvm || p->encrypt || p->btrfs_subvols) {
        PartSpec *sys = &parts[i++];
        memset(sys, 0, sizeof *sys);
        if (p->btrfs_subvols) sys->fs = FS_BTRFS;
        else sys->fs = FS_EXT4;      /* actual fs decided by the stack */
        snprintf(sys->mountpoint, sizeof sys->mountpoint, "/");
        sys->size_mib = 0;           /* rest of disk */
        snprintf(sys->label, sizeof sys->label, "system");
        p->n_parts++;
    } else {
        if (p->swap_enabled && swap_mib > 0) {
            PartSpec *sw = &parts[i++];
            memset(sw, 0, sizeof *sw);
            sw->fs = FS_SWAP;
            snprintf(sw->mountpoint, sizeof sw->mountpoint, "swap");
            sw->size_mib = swap_mib;
            snprintf(sw->label, sizeof sw->label, "swap");
            p->n_parts++;
        }
        PartSpec *root = &parts[i++];
        memset(root, 0, sizeof *root);
        root->fs = FS_EXT4;
        snprintf(root->mountpoint, sizeof root->mountpoint, "/");
        root->size_mib = 0;      /* rest of disk */
        snprintf(root->label, sizeof root->label, "root");
        p->n_parts++;
        if (p->separate_home) {
            PartSpec *home = &parts[i++];
            memset(home, 0, sizeof *home);
            home->fs = FS_EXT4;
            snprintf(home->mountpoint, sizeof home->mountpoint, "/home");
            home->size_mib = home_mib;
            snprintf(home->label, sizeof home->label, "home");
            p->n_parts++;
        }
    }

    /* number partitions 1..n (sfdisk orders them) */
    for (size_t k = 0; k < p->n_parts; k++) parts[k].number = (int)k + 1;

    disks_plan_stack(d, uefi, p);
    return true;
}

char *disks_sfdisk_script(const Disk *d, const LinguaProfile *p)
{
    (void)d;
    char *tbl = xstrdup("label: gpt\n");

    for (size_t i = 0; i < p->n_parts; i++) {
        const PartSpec *s = &p->parts[i];
        const char *type;
        if (disks_is_esp(s)) type = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"; /* ESP */
        else if (s->fs == FS_SWAP) type = "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F";
        else type = "Linux filesystem";

        char *old = tbl;
        if (s->size_mib)
            tbl = xasprintf("%ssize=%lluMiB, type=%s, name=%s\n", old,
                            (unsigned long long)s->size_mib, type,
                            s->label[0] ? s->label : "part");
        else
            tbl = xasprintf("%stype=%s, name=%s\n", old, type,
                            s->label[0] ? s->label : "part");
        free(old);
    }
    return tbl;
}

/* ------------------------------------------------------------ apply */

static bool mkfs_one(const PartSpec *s, const char *dev, char **err)
{
    Argv a;
    switch (s->fs) {
    case FS_EXT4:
        argv_init(&a, "mkfs.ext4", "-F", "-L", s->label[0] ? s->label : "root", dev, NULL);
        break;
    case FS_BTRFS:
        argv_init(&a, "mkfs.btrfs", "-f", "-L", s->label[0] ? s->label : "root", dev, NULL);
        break;
    case FS_XFS:
        argv_init(&a, "mkfs.xfs", "-f", "-L", s->label[0] ? s->label : "root", dev, NULL);
        break;
    case FS_F2FS:
        argv_init(&a, "mkfs.f2fs", "-f", "-l", s->label[0] ? s->label : "root", dev, NULL);
        break;
    case FS_VFAT:
        argv_init(&a, "mkfs.vfat", "-F", "32", "-n", "ESP", dev, NULL);
        break;
    case FS_SWAP:
        argv_init(&a, "mkswap", "-L", s->label[0] ? s->label : "swap", dev, NULL);
        break;
    default:
        if (err) *err = xasprintf("unsupported filesystem");
        return false;
    }
    bool ok = run_or_fail(a.v, err);
    argv_free(&a);
    return ok;
}

static const char *stack_container_name(const LinguaProfile *p)
{
    (void)p;
    return "lingua-crypt";       /* /dev/mapper/lingua-crypt */
}

static bool lvm_lv_create(const char *name, uint64_t size_mib, bool rest,
                          char **err);

bool disks_apply(const Disk *d, const LinguaProfile *p, char **err)
{
    bool stacked = p->use_lvm || p->encrypt || p->btrfs_subvols;

    /* 1. wipe + sfdisk */
    LOG_STEP("Partitioning %s", d->path);
    {
        char *script = disks_sfdisk_script(d, p);
        char *tmpfile = xasprintf("/tmp/lingua-sfdisk.%d", (int)getpid());
        if (write_file_atomic(tmpfile, script, strlen(script)) != 0) {
            free(script); free(tmpfile);
            *err = xasprintf("cannot write sfdisk script");
            return false;
        }
        free(script);
        /* sfdisk reads stdin; use a shell only for the redirect, script file
         * content is generated locally (no user data interpolated) */
        char *cmd = xasprintf("sfdisk --quiet --wipe always '%s' < '%s'", d->path, tmpfile);
        int rc = run_cmd_status(cmd);
        free(cmd);
        unlink(tmpfile);
        free(tmpfile);
        if (rc != 0) { *err = xasprintf("sfdisk failed on %s", d->path); return false; }
    }

    /* 2. reread partitions + settle */
    run_cmd_status("udevadm settle");

    /* find the ESP and the "system" partition (mountpoint /) */
    const PartSpec *esp = NULL, *syspart = NULL;
    for (size_t i = 0; i < p->n_parts; i++) {
        if (disks_is_esp(&p->parts[i])) esp = &p->parts[i];
        if (str_ieq(p->parts[i].mountpoint, "/")) syspart = &p->parts[i];
    }
    if (stacked && !syspart) {
        *err = xasprintf("stacked storage (LUKS/LVM/btrfs) needs a system partition");
        return false;
    }

    char *root_dev = NULL, *home_dev = NULL, *swap_dev = NULL;
    char *cont = NULL, *top = NULL;      /* stack container unwrapping */

    if (stacked) {
        cont = disks_part_dev(d->path, syspart->number);
        top = cont;

        if (p->encrypt) {
            LOG_STEP("Encrypting %s (LUKS2)", cont);
            if (!disks_luks_format(cont, stack_container_name(p), p, err)) {
                free(cont);
                return false;
            }
            top = xasprintf("/dev/mapper/%s", stack_container_name(p));
        }

        if (p->btrfs_subvols) {
            if (!disks_btrfs_make_subvols(top, err)) {
                if (top != cont) free(top);
                free(cont);
                return false;
            }
            root_dev = xstrdup(top);
        } else if (p->use_lvm) {
            if (!disks_lvm_setup(top, p, err)) {
                if (top != cont) free(top);
                free(cont);
                return false;
            }
            uint64_t swap_mib = p->swap_enabled ? p->swap_mib : 0;
            if (swap_mib > 0) {
                if (!lvm_lv_create("swap", swap_mib, false, err)) goto stack_fail;
                swap_dev = xasprintf("/dev/lingua/swap");
                Argv a;
                argv_init(&a, "mkswap", "-L", "swap", swap_dev, NULL);
                if (!run_or_fail(a.v, err)) { argv_free(&a); goto stack_fail; }
                argv_free(&a);
            }
            if (p->separate_home) {
                if (!lvm_lv_create("home", 0, false, err)) goto stack_fail;
                home_dev = xasprintf("/dev/lingua/home");
                PartSpec hs = { .fs = FS_EXT4 };
                snprintf(hs.label, sizeof hs.label, "home");
                if (!mkfs_one(&hs, home_dev, err)) goto stack_fail;
            }
            if (!lvm_lv_create("root", 0, true, err)) goto stack_fail;
            root_dev = xasprintf("/dev/lingua/root");
            PartSpec rs = { .fs = FS_EXT4 };
            snprintf(rs.label, sizeof rs.label, "root");
            if (!mkfs_one(&rs, root_dev, err)) goto stack_fail;
        } else {
            /* plain LUKS container -> ext4 inside */
            PartSpec rs = { .fs = FS_EXT4 };
            snprintf(rs.label, sizeof rs.label, "root");
            if (!mkfs_one(&rs, top, err)) {
                if (top != cont) free(top);
                free(cont);
                return false;
            }
            root_dev = xstrdup(top);
        }
    } else {
        /* plain layout: mkfs each partition per plan */
        for (size_t i = 0; i < p->n_parts; i++) {
            const PartSpec *s = &p->parts[i];
            char *dev = disks_part_dev(d->path, s->number);
            char *h = size_human(s->size_mib * 1024ULL * 1024ULL);
            LOG_STEP("Formatting %s as %s (%s)", dev, fs_str(s->fs),
                     s->size_mib ? h : "rest of disk");
            free(h);
            if (!mkfs_one(s, dev, err)) {
                free(dev);
                return false;
            }
            if (str_ieq(s->mountpoint, "/")) root_dev = xstrdup(dev);
            if (str_ieq(s->mountpoint, "/home")) home_dev = xstrdup(dev);
            if (s->fs == FS_SWAP) swap_dev = xstrdup(dev);
            free(dev);
        }
    }

    if (top != cont) { free(top); top = NULL; }
    free(cont); cont = NULL;

    /* 4. mount the root filesystem */
    LOG_STEP("Mounting target at %s", LINGUA_TARGET);
    mkdir_p(LINGUA_TARGET);

    if (stacked && p->btrfs_subvols) {
        if (!disks_btrfs_mount_subvols(root_dev, p, err))
            goto mount_fail;
    } else {
        Argv a;
        argv_init(&a, "mount", root_dev, LINGUA_TARGET, NULL);
        if (!run_or_fail(a.v, err)) { argv_free(&a); goto mount_fail; }
        argv_free(&a);
    }

    if (esp) {
        char *edev = disks_part_dev(d->path, esp->number);
        char *edir = xasprintf("%s/boot/efi", LINGUA_TARGET);
        mkdir_p(edir);
        Argv a;
        argv_init(&a, "mount", edev, edir, NULL);
        bool ok = run_or_fail(a.v, err);
        argv_free(&a);
        free(edev); free(edir);
        if (!ok) goto mount_fail;
    }

    if (home_dev) {
        char *hdir = xasprintf("%s/home", LINGUA_TARGET);
        mkdir_p(hdir);
        Argv a;
        argv_init(&a, "mount", home_dev, hdir, NULL);
        bool ok = run_or_fail(a.v, err);
        argv_free(&a);
        free(hdir);
        if (!ok) goto mount_fail;
    }

    if (swap_dev) {
        Argv a;
        argv_init(&a, "swapon", swap_dev, NULL);
        run_or_fail(a.v, err);        /* swap failing is non-fatal */
        argv_free(&a);
    }

    /* 5. fstab (+ crypttab for LUKS) */
    {
        char *fstab = disks_gen_fstab(p);
        char *fpath = xasprintf("%s/etc", LINGUA_TARGET);
        mkdir_p(fpath);
        free(fpath);
        char *ffile = xasprintf("%s/etc/fstab", LINGUA_TARGET);
        write_file_atomic(ffile, fstab, strlen(fstab));
        free(ffile);
        free(fstab);
        LOG_DBG("fstab written");
    }
    if (p->encrypt) {
        char *ct = disks_gen_crypttab(p);
        if (ct) {
            char *cfile = xasprintf("%s/etc/crypttab", LINGUA_TARGET);
            write_file_atomic(cfile, ct, strlen(ct));
            free(cfile);
            free(ct);
            LOG_STEP("crypttab written (LUKS root)");
        }
    }

    free(root_dev); free(home_dev); free(swap_dev);
    return true;

stack_fail:
    if (top && top != cont) free(top);
    free(cont);
mount_fail:
    free(root_dev); free(home_dev); free(swap_dev);
    return false;
}

char *disks_gen_fstab(const LinguaProfile *p)
{
    /* stable, UUID-based fstab from the applied layout. For stacked storage
     * the root/home/swap entries reference the DEVICES THE OS SEES AT BOOT
     * (mapper volumes / subvol mounts), not the raw partitions. */
    bool stacked = p->use_lvm || p->encrypt || p->btrfs_subvols;
    char *out = xstrdup(
        "# /etc/fstab — generated by Lingua\n"
        "# <file system>  <mount point>  <type>  <options>         <dump> <pass>\n");

    /* helper: emit one line resolving UUID via blkid (fallback: device) */
    #define FSTAB_LINE(dev_, mp_, type_, opts_, pass_) do {                      \
        char *_d = (dev_);                                                       \
        char *_b = run_capture((char *[]){ "blkid", "-s", "UUID", "-o", "value", \
                                           _d, NULL });                          \
        char *_src;                                                              \
        if (_b) { str_trim(_b);                                                  \
            _src = *_b ? xasprintf("UUID=%s", _b) : xstrdup(_d);                 \
            free(_b); }                                                          \
        else _src = xstrdup(_d);                                                 \
        char *_line = xasprintf("%-16s %-12s %-6s %-24s 0 %d\n",                \
                                _src, (mp_), (type_), (opts_), (pass_));          \
        char *_old = out;                                                        \
        out = xasprintf("%s%s", _old, _line);                                    \
        free(_old); free(_line); free(_src); free(_d);                           \
    } while (0)

    if (stacked) {
        /* ESP stays a plain partition entry */
        const PartSpec *esp = NULL;
        for (size_t i = 0; i < p->n_parts; i++)
            if (disks_is_esp(&p->parts[i])) esp = &p->parts[i];

        if (p->btrfs_subvols) {
            const char *bd = "/dev/mapper/lingua-crypt";
            /* with LUKS+btrfs the fs sits behind the mapper; without LUKS it
             * is the raw partition — resolve at apply time is not possible
             * here, so reference the mapper when encrypted, else partition */
            char *sysdev;
            const PartSpec *syspart = NULL;
            for (size_t i = 0; i < p->n_parts; i++)
                if (str_ieq(p->parts[i].mountpoint, "/")) syspart = &p->parts[i];
            if (p->encrypt) sysdev = xstrdup(bd);
            else sysdev = disks_part_dev(p->target_disk, syspart->number);
            char *opts = xasprintf("defaults,subvol=@%s", p->encrypt ? "" : "");
            FSTAB_LINE(xstrdup(sysdev), "/", "btrfs", "defaults,subvol=@", 1);
            free(opts); free(sysdev);
        } else if (p->use_lvm) {
            if (p->encrypt) {
                /* crypttab handles the container; fstab uses the LVs */
            }
            FSTAB_LINE(xstrdup("/dev/lingua/root"), "/", "ext4", "defaults,relatime", 1);
            if (p->separate_home)
                FSTAB_LINE(xstrdup("/dev/lingua/home"), "/home", "ext4", "defaults", 2);
            if (p->swap_enabled && p->swap_mib > 0)
                FSTAB_LINE(xstrdup("/dev/lingua/swap"), "none", "swap", "sw", 0);
        } else {
            /* plain LUKS: ext4 inside the mapper */
            FSTAB_LINE(xstrdup("/dev/mapper/lingua-crypt"), "/", "ext4",
                       "defaults,relatime", 1);
        }
        if (esp) {
            char *edev = disks_part_dev(p->target_disk, esp->number);
            FSTAB_LINE(edev, "/boot/efi", "vfat", "umask=0077", 2);
        }
    } else {
        for (size_t i = 0; i < p->n_parts; i++) {
            const PartSpec *s = &p->parts[i];
            char *dev = disks_part_dev(p->target_disk, s->number);
            const char *type = s->fs == FS_VFAT ? "vfat" : s->fs == FS_SWAP ? "swap" : fs_str(s->fs);
            const char *opts = disks_is_esp(s) ? "umask=0077" :
                               s->fs == FS_SWAP ? "sw"  :
                               str_ieq(s->mountpoint, "/") ? "defaults,relatime" : "defaults";
            int pass = str_ieq(s->mountpoint, "/") ? 1 : 2;
            FSTAB_LINE(dev, s->fs == FS_SWAP ? "none" : s->mountpoint, type, opts,
                       s->fs == FS_SWAP ? 0 : pass);
        }
    }
    #undef FSTAB_LINE
    return out;
}

bool disks_unmount_all(void)
{
    char *cmd = xasprintf("umount -R %s 2>/dev/null || true", LINGUA_TARGET);
    int rc = run_cmd_status(cmd);
    free(cmd);
    return rc == 0;
}

/* ================================================================ storage stack
 *
 * Layout model (guided, phase 3):
 *
 *   plain:        [ESP] [swap] [root ext4] ([home ext4])
 *   luks:         [ESP] [LUKS(root) -> ext4]                     (home inside root)
 *   lvm:          [ESP] [LVM: /dev/lingua/root (+home, +swap as LVs)]
 *   luks+lvm:     [ESP] [LUKS(lvm-pv) -> VG lingua -> LVs]
 *   btrfs subvols:[ESP] [btrfs: @ @home @log @snapshots]         (swap off)
 *
 * ESP is never encrypted (firmware must read it). With the stack on, swap
 * prefers an LV inside the container when LVM is used; a plaintext swap
 * partition is kept only in plain mode.
 */

void disks_plan_stack(const Disk *d, bool uefi, LinguaProfile *p)
{
    (void)d; (void)uefi;
    /* The stack only constrains guided mode; manual layouts bring their own
     * partitions and the caller is responsible for stacking them.  Nothing
     * extra to emit in the partition table itself — the container IS the
     * system partition planned above.  This function exists so the plan is
     * complete for the summary/dryrun renderer: mark the container. */
    if (!p->use_lvm && !p->encrypt && !p->btrfs_subvols) return;
    for (size_t i = 0; i < p->n_parts; i++) {
        if (str_ieq(p->parts[i].mountpoint, "/"))
            snprintf(p->parts[i].label, sizeof p->parts[i].label, "system");
    }
}

/* LUKS2 format (cryptsetup luksFormat).  Passphrase arrives from the socket
 * on stdin — argv stays passphrase-free (never in ps output). */
bool disks_luks_format(const char *dev, const char *name, const LinguaProfile *p,
                       char **err)
{
    (void)name;
    if (!p->luks_pass_set || !p->luks_passphrase[0]) {
        *err = xasprintf("LUS encryption requested but no passphrase set");
        return false;
    }
    LOG_STEP("Formatting %s as LUKS2 container", dev);
    /* passphrase via stdin: write to a 0600 tmpfs file cryptsetup reads */
    char *keyfile = xasprintf("/run/lingua-luks-key.%d", (int)getpid());
    int fd = open(keyfile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        *err = xasprintf("cannot create keyfile");
        free(keyfile);
        return false;
    }
    size_t plen = strlen(p->luks_passphrase);
    if (write(fd, p->luks_passphrase, plen) != (ssize_t)plen) {
        close(fd); unlink(keyfile); free(keyfile);
        *err = xasprintf("keyfile write failed");
        return false;
    }
    close(fd);

    Argv a;
    argv_init(&a, "cryptsetup", "luksFormat", "--type", "luks2",
              "--key-file", keyfile, "--batch-mode", dev, NULL);
    bool ok = run_or_fail(a.v, err);
    argv_free(&a);
    if (ok) {
        argv_init(&a, "cryptsetup", "luksOpen", "--key-file", keyfile,
                  dev, name, NULL);
        ok = run_or_fail(a.v, err);
        argv_free(&a);
    }
    unlink(keyfile);
    free(keyfile);
    return ok;
}

bool disks_luks_open(const char *dev, const char *name, const LinguaProfile *p,
                     char **err)
{
    if (!p->luks_pass_set || !p->luks_passphrase[0]) {
        *err = xasprintf("LUKS passphrase required to open %s", dev);
        return false;
    }
    char *keyfile = xasprintf("/run/lingua-luks-key.%d", (int)getpid());
    int fd = open(keyfile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) { free(keyfile); *err = xasprintf("cannot create keyfile"); return false; }
    size_t plen = strlen(p->luks_passphrase);
    if (write(fd, p->luks_passphrase, plen) != (ssize_t)plen) {
        close(fd); unlink(keyfile); free(keyfile);
        *err = xasprintf("keyfile write failed");
        return false;
    }
    close(fd);
    Argv a;
    argv_init(&a, "cryptsetup", "luksOpen", "--key-file", keyfile, dev, name, NULL);
    bool ok = run_or_fail(a.v, err);
    argv_free(&a);
    unlink(keyfile);
    free(keyfile);
    return ok;
}

/* LVM: one PV on the (possibly LUKS-opened) device, VG "lingua", LVs for
 * root (+home, +swap).  Returns the /dev/mapper paths via the err pointer
 * tricks-free: LV names are deterministic (/dev/lingua/root etc.). */
bool disks_lvm_setup(const char *pv_dev, const LinguaProfile *p, char **err)
{
    (void)p;
    LOG_STEP("Creating LVM volume group 'lingua' on %s", pv_dev);
    Argv a;
    argv_init(&a, "pvcreate", "--force", "--yes", pv_dev, NULL);
    if (!run_or_fail(a.v, err)) { argv_free(&a); return false; }
    argv_free(&a);
    argv_init(&a, "vgcreate", "--yes", "lingua", pv_dev, NULL);
    if (!run_or_fail(a.v, err)) { argv_free(&a); return false; }
    argv_free(&a);
    return true;
}

static bool lvm_lv_create(const char *name, uint64_t size_mib, bool rest,
                          char **err)
{
    Argv a;
    if (rest)
        argv_init(&a, "lvcreate", "--yes", "-l", "100%FREE", "-n", name,
                  "lingua", NULL);
    else
        argv_init(&a, "lvcreate", "--yes", "-L",
                  xasprintf("%llum", (unsigned long long)size_mib),
                  "-n", name, "lingua", NULL);
    bool ok = run_or_fail(a.v, err);
    argv_free(&a);
    return ok;
}

bool disks_btrfs_make_subvols(const char *dev, char **err)
{
    LOG_STEP("Creating btrfs subvolumes on %s", dev);
    /* temporary mount to create subvolumes */
    mkdir_p("/mnt/lingua-btrfs");
    Argv a;
    argv_init(&a, "mount", "-t", "btrfs", dev, "/mnt/lingua-btrfs", NULL);
    if (!run_or_fail(a.v, err)) { argv_free(&a); return false; }
    argv_free(&a);
    static const char *sv[] = { "@", "@/home", "@/log", "@/snapshots" };
    for (size_t i = 0; i < sizeof sv / sizeof sv[0]; i++) {
        char *path = xasprintf("/mnt/lingua-btrfs/%s", sv[i]);
        if (mkdir(path, 0755) != 0 && errno != EEXIST) {
            *err = xasprintf("mkdir %s: %s", path, strerror(errno));
            free(path);
            return false;
        }
        free(path);
    }
    argv_init(&a, "umount", "/mnt/lingua-btrfs", NULL);
    bool ok = run_or_fail(a.v, err);
    argv_free(&a);
    return ok;
}

bool disks_btrfs_mount_subvols(const char *dev, const LinguaProfile *p, char **err)
{
    (void)p;
    /* mount @ at LINGUA_TARGET with subvol options, then @home/@log inside */
    mkdir_p(LINGUA_TARGET);
    char *opt = xasprintf("subvol=@");
    Argv a;
    argv_init(&a, "mount", "-t", "btrfs", "-o", opt, dev, LINGUA_TARGET, NULL);
    if (!run_or_fail(a.v, err)) { free(opt); argv_free(&a); return false; }
    argv_free(&a);
    free(opt);
    static const struct { const char *sv; const char *dir; } subs[] = {
        { "home", "home" }, { "log", "var/log" }, { "snapshots", ".snapshots" },
    };
    for (size_t i = 0; i < sizeof subs / sizeof subs[0]; i++) {
        char *dir = xasprintf("%s/%s", LINGUA_TARGET, subs[i].dir);
        mkdir_p(dir);
        char *o = xasprintf("subvol=@/%s", subs[i].sv);
        argv_init(&a, "mount", "-t", "btrfs", "-o", o, dev, dir, NULL);
        bool ok = run_or_fail(a.v, err);
        argv_free(&a);
        free(o); free(dir);
        if (!ok) return false;
    }
    return true;
}

char *disks_gen_crypttab(const LinguaProfile *p)
{
    if (!p->encrypt) return NULL;
    /* crypttab for the LUKS container; the UUID of the *system partition*
     * is resolved here (blkid at apply time — it exists on disk already). */
    const PartSpec *syspart = NULL;
    for (size_t i = 0; i < p->n_parts; i++)
        if (str_ieq(p->parts[i].mountpoint, "/")) syspart = &p->parts[i];
    if (!syspart) return NULL;

    char *dev = disks_part_dev(p->target_disk, syspart->number);
    char *uuid = run_capture((char *[]){ "blkid", "-s", "UUID", "-o", "value", dev, NULL });
    free(dev);
    char *out;
    if (uuid && *uuid) {
        str_trim(uuid);
        out = xasprintf("# /etc/crypttab — generated by Lingua\n"
                        "%s UUID=%s none luks\n",
                        stack_container_name(p), uuid);
        free(uuid);
    } else {
        free(uuid);
        /* no blkid result (very early boot, unusual): name by device path */
        char *dev2 = disks_part_dev(p->target_disk, syspart->number);
        out = xasprintf("# /etc/crypttab — generated by Lingua\n"
                        "%s %s none luks\n",
                        stack_container_name(p), dev2);
        free(dev2);
    }
    return out;
}
