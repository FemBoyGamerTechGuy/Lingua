/*
 * disks.h — block device detection + guided/semi/manual partitioning.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_DISKS_H
#define LINGUA_DISKS_H

#include "profile.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char     path[64];        /* /dev/vda */
    char     model[96];
    uint64_t size_bytes;
    bool     removable;
    bool     is_installer_medium;  /* the ISO itself — never offer as target */
    bool     has_partitions;
} Disk;

typedef struct {
    Disk disks[LINGUA_MAX_DISKS];
    size_t n;
} DiskList;

/* lsblk-free detection: works off /sys/block + /dev entries. */
void disks_scan(DiskList *out);
const Disk *disks_find(const DiskList *l, const char *path);
bool disks_greater_than_min(const Disk *d, uint64_t min_mib);

/* --- partition plan generation --- */

/* Build the default layout for guided / semi-guided mode.
 * UEFI: ESP 512MiB (vfat, /boot/efi) + optional swap + root (rest).
 * BIOS: optional swap + root (rest); GRUB/Limine go in the MBR.
 * returns false + malloc'd error when the disk is too small. */
bool disks_plan_guided(const Disk *d, bool uefi, LinguaProfile *p, char **err);

/* Render a partition table as an sfdisk script (malloc'd). */
char *disks_sfdisk_script(const Disk *d, const LinguaProfile *p);

/* Apply the plan: run sfdisk, mkfs, swaplabel, mount under LINGUA_TARGET,
 * generate fstab. Each step logs. err is malloc'd on failure. */
bool disks_apply(const Disk *d, const LinguaProfile *p, char **err);

/* Unmount everything under LINGUA_TARGET (and LUKS close if used). */
bool disks_unmount_all(void);

/* fstab generation from currently mounted targets. */
char *disks_gen_fstab(const LinguaProfile *p);

/* ---------------------------------------------------------- storage stack
 * Phase 3: LUKS full-disk encryption, LVM volume management, btrfs
 * subvolume layouts and /home separation, layered on the partition plan:
 *
 *   partitions (sfdisk) -> [LUKS] -> [LVM] -> filesystems -> mounts
 *
 * guided planning picks the layout; disks_apply() executes it.
 */

/* Extend the guided plan for the selected stack (called by plan_guided).
 * - luks: root (and separate home) become LUKS containers; the ESP and
 *   /boot stay plaintext for bootability.
 * - lvm: root+home(+swap) live inside one LUKS-or-plain partition as
 *   logical volumes of VG "lingua".
 * - btrfs: one partition, subvolumes @ @home @log @snapshots, swapfile off
 *   in phase 1 (swap partition still possible without LVM).
 * - separate_home: /home gets its own partition (or LV, or subvolume). */
void disks_plan_stack(const Disk *d, bool uefi, LinguaProfile *p);

/* Apply-time helpers used by disks_apply(). */
bool disks_luks_format(const char *dev, const char *name, const LinguaProfile *p,
                       char **err);
bool disks_luks_open(const char *dev, const char *name, const LinguaProfile *p,
                     char **err);
bool disks_lvm_setup(const char *pv_dev, const LinguaProfile *p, char **err);
bool disks_btrfs_make_subvols(const char *dev, char **err);
bool disks_btrfs_mount_subvols(const char *dev, const LinguaProfile *p, char **err);

/* /etc/crypttab content for the LUKS containers of this profile (NULL when
 * not encrypted). Caller frees. */
char *disks_gen_crypttab(const LinguaProfile *p);

/* Helpers used by engines to locate mounted partitions */
char *disks_part_dev(const char *disk, int number);   /* /dev/vda1 (handles nvme) */
bool  disks_is_esp(const PartSpec *ps);

#endif
