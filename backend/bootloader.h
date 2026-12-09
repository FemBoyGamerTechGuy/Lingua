/*
 * bootloader.h — bootloader installation for the installed system.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Phase-1 policy (matches the user's requirement):
 *   BIOS (MBR):  GRUB or Limine ONLY (support for other BIOS bootloaders
 *                is limited, so the installer deliberately offers just the
 *                two that are rock-solid)
 *   UEFI:        GRUB, Limine, systemd-boot, EFISTUB
 *
 * Limine config follows the v12.x syntax (CONFIG.md of limine v12.11.3):
 *   /<entry title>
 *       protocol: linux
 *       path: boot():/boot/vmlinuz
 *       module_path: boot():/boot/initramfs.img
 *       cmdline: root=UUID=... quiet splash
 */
#ifndef LINGUA_BOOTLOADER_H
#define LINGUA_BOOTLOADER_H

#include "disks.h"
#include "profile.h"

#include <stdbool.h>

/* Which bootloaders may be offered for the current firmware. */
typedef struct {
    bool grub;
    bool limine;
    bool systemd_boot;
    bool efistub;
} BootloaderOptions;
BootloaderOptions bootloader_available(bool uefi_firmware);

/* Install the selected bootloader into the mounted target.
 * Handles: package install (distro-aware), config generation, ESP/MBR parts. */
bool bootloader_install(const LinguaProfile *p, const Disk *disk, char **err);

/* Limine config generation (exposed for unit tests). */
char *bootloader_limine_conf(const LinguaProfile *p, const char *kernel_ver,
                             const char *root_uuid);

/* GRUB config generation (exposed for unit tests). */
char *bootloader_grub_cfg(const LinguaProfile *p, const char *root_uuid);

/* helpers */
bool bootloader_package_install(const LinguaProfile *p, char **err);
bool bootloader_limine_supports(const char *distro);

#endif
