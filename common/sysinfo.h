/*
 * sysinfo.h — hardware probing + the VM-only safety guard.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_SYSINFO_H
#define LINGUA_SYSINFO_H

#include <stdbool.h>
#include <stdint.h>

/* --- firmware --- */
bool sys_is_uefi(void);          /* [ -d /sys/firmware/efi ] */

/* --- VM guard -----------------------------------------------------------
 * Lingua phase 1 is VM-only: it refuses to touch disks on bare metal.
 * The guard checks (in order):
 *   1. LINGUA_UNSAFE=1 env var  — explicit operator override (logs loudly)
 *   2. systemd-detect-virt -v   — says "qemu" / "kvm" / "vmware" / ...
 *   3. DMI product/vendor strings (QEMU, VMware, VirtualBox, ...)
 * If none says "VM", refuse.
 * ----------------------------------------------------------------------- */
typedef enum {
    VMGUARD_VM = 0,          /* running inside a VM — allowed */
    VMGUARD_BARE_METAL,      /* physical hardware — refuse */
    VMGUARD_OVERRIDDEN       /* bare metal but LINGUA_UNSAFE=1 was set */
} VmGuardResult;

VmGuardResult vm_guard_check(char **reason);   /* malloc'd human reason */
bool vm_guard_allow(char **reason);            /* VM or override */
bool sys_is_live_iso(void);                    /* running from Lingua live env */

/* --- CPU --- */
bool sys_has_internet(void);   /* quick connectivity check (kernel.org HEAD) */

/* --- platform for package selection --- */
const char *sys_arch(void);     /* x86_64 / aarch64 */

#endif
