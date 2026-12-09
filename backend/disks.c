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

    if (uefi && disk_mib < esp_mib + root_min + swap_mib) {
        *err = xasprintf("disk %s (%llu MiB) too small for a UEFI install (need >= %llu MiB)",
                         d->path, (unsigned long long)disk_mib,
                         (unsigned long long)(esp_mib + root_min + swap_mib));
        return false;
    }
    if (!uefi && disk_mib < root_min + swap_mib) {
        *err = xasprintf("disk %s (%llu MiB) too small (need >= %llu MiB)",
                         d->path, (unsigned long long)disk_mib,
                         (unsigned long long)(root_min + swap_mib));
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

    /* number partitions 1..n (sfdisk orders them) */
    for (size_t k = 0; k < p->n_parts; k++) parts[k].number = (int)k + 1;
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

bool disks_apply(const Disk *d, const LinguaProfile *p, char **err)
{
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

    /* 3. mkfs each */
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
        free(dev);
    }

    /* 4. mount under target, deepest path last via simple ordering by depth */
    LOG_STEP("Mounting target at %s", LINGUA_TARGET);
    mkdir_p(LINGUA_TARGET);

    /* sort mount specs by path depth (root first, ESP after root) */
    int order[16];
    for (size_t i = 0; i < p->n_parts; i++) order[i] = (int)i;
    for (size_t i = 0; i < p->n_parts; i++) {
        for (size_t j = i + 1; j < p->n_parts; j++) {
            int di = 0, dj = 0;
            for (const char *c = p->parts[i].mountpoint; *c; c++) if (*c == '/') di++;
            for (const char *c = p->parts[j].mountpoint; *c; c++) if (*c == '/') dj++;
            if (dj < di) { int t = order[i]; order[i] = order[j]; order[j] = t; }
        }
    }

    for (size_t k = 0; k < p->n_parts; k++) {
        const PartSpec *s = &p->parts[order[k]];
        if (s->fs == FS_SWAP) continue;
        char *dev = disks_part_dev(d->path, s->number);
        char *dir = xasprintf("%s%s", LINGUA_TARGET, s->mountpoint);
        if (!is_dir(dir)) mkdir_p(dir);
        const char *fstype = s->fs == FS_VFAT ? "vfat" :
                             s->fs == FS_BTRFS ? "btrfs" : fs_str(s->fs);
        if (mount(dev, dir, fstype, 0, NULL) != 0) {
            *err = xasprintf("mount %s at %s failed: %s", dev, dir, strerror(errno));
            free(dev); free(dir);
            return false;
        }
        LOG_DBG("mounted %s -> %s", dev, dir);
        free(dev); free(dir);
    }

    /* 5. fstab */
    char *fstab = disks_gen_fstab(p);
    char *fpath = xasprintf("%s/etc", LINGUA_TARGET);
    mkdir_p(fpath);
    free(fpath);
    char *ffile = xasprintf("%s/etc/fstab", LINGUA_TARGET);
    write_file_atomic(ffile, fstab, strlen(fstab));
    LOG_DBG("fstab written");
    free(ffile);
    free(fstab);

    return true;
}

char *disks_gen_fstab(const LinguaProfile *p)
{
    /* stable, UUID-based fstab from the applied layout */
    char *out = xstrdup(
        "# /etc/fstab — generated by Lingua\n"
        "# <file system>  <mount point>  <type>  <options>         <dump> <pass>\n");
    for (size_t i = 0; i < p->n_parts; i++) {
        const PartSpec *s = &p->parts[i];
        char *dev = disks_part_dev(p->target_disk, s->number);
        char *blkid = run_capture((char *[]){ "blkid", "-s", "UUID", "-o", "value", dev, NULL });
        char *src;
        if (blkid) {
            str_trim(blkid);
            if (*blkid) src = xasprintf("UUID=%s", blkid);
            else src = xstrdup(dev);
            free(blkid);
        } else {
            src = xstrdup(dev);
        }
        const char *type = s->fs == FS_VFAT ? "vfat" : s->fs == FS_SWAP ? "swap" : fs_str(s->fs);
        const char *opts = disks_is_esp(s) ? "umask=0077" :
                           s->fs == FS_SWAP ? "sw"  :
                           str_ieq(s->mountpoint, "/") ? "defaults,relatime" : "defaults";
        int pass = str_ieq(s->mountpoint, "/") ? 1 : 2;
        char *line = xasprintf("%-16s %-12s %-6s %-18s 0 %d\n",
                               src, s->mountpoint, type, opts,
                               s->fs == FS_SWAP ? 0 : pass);
        char *old = out;
        out = xasprintf("%s%s", old, line);
        free(old);
        free(line);
        free(src);
        free(dev);
    }
    return out;
}

bool disks_unmount_all(void)
{
    char *cmd = xasprintf("umount -R %s 2>/dev/null || true", LINGUA_TARGET);
    int rc = run_cmd_status(cmd);
    free(cmd);
    return rc == 0;
}
