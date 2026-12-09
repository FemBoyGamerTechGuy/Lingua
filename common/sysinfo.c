/*
 * sysinfo.c — hardware probing + VM-only safety guard.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sysinfo.h"
#include "lingua.h"
#include "log.h"
#include "proc.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool sys_is_uefi(void)
{
    return is_dir("/sys/firmware/efi");
}

static char *read_trim(const char *path)
{
    char *s = read_file_all(path, NULL);
    if (!s) return NULL;
    return str_trim(s);   /* takes ownership */
}

static bool dmi_says_vm(void)
{
    static const char *paths[] = {
        "/sys/class/dmi/id/product_name",
        "/sys/class/dmi/id/sys_vendor",
        "/sys/class/dmi/id/board_name",
    };
    static const char *needles[] = {
        "qemu", "kvm", "vmware", "virtualbox", "vbox", "xen", "hyper-v",
        "parallels", "bhyve", "virtual machine", "virtual-platform",
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        char *s = read_trim(paths[i]);
        if (!s) continue;
        for (size_t j = 0; j < sizeof needles / sizeof needles[0]; j++) {
            if (strcasestr(s, needles[j])) { free(s); return true; }
        }
        free(s);
    }
    /* cloud VMs often say "Amazon EC2", "Google Compute Engine", ... */
    char *uuid = read_trim("/sys/hypervisor/uuid");
    if (uuid && *uuid) { free(uuid); return true; }   /* Xen-style hypervisor dir */
    return false;
}

VmGuardResult vm_guard_check(char **reason)
{
    const char *ovr = getenv("LINGUA_UNSAFE");
    bool overridden = ovr && *ovr && str_ieq(ovr, "1");

    /* 1. systemd-detect-virt (available on every modern distro) */
    char *out = run_capture((char *[]){ "systemd-detect-virt", "--vm", NULL });
    if (out) {
        str_trim(out);
        bool is_vm = !str_ieq(out, "none") && out[0] != '\0';
        free(out);
        if (is_vm) {
            if (reason) *reason = xasprintf("virtualization detected by systemd-detect-virt");
            return VMGUARD_VM;
        }
    }

    /* 2. DMI strings */
    if (dmi_says_vm()) {
        if (reason) *reason = xasprintf("virtualization detected via DMI strings");
        return VMGUARD_VM;
    }

    /* 3. Microsoft Hyper-V / VMware CPU leaf via /proc/cpuinfo flags */
    char *cpuinfo = read_file_all("/proc/cpuinfo", NULL);
    if (cpuinfo) {
        if (strcasestr(cpuinfo, "hypervisor")) {
            free(cpuinfo);
            if (reason) *reason = xasprintf("hypervisor flag set in /proc/cpuinfo");
            return VMGUARD_VM;
        }
        free(cpuinfo);
    }

    if (overridden) {
        if (reason) *reason = xasprintf("bare metal, override LINGUA_UNSAFE=1 set — disk access allowed");
        return VMGUARD_OVERRIDDEN;
    }
    if (reason) *reason = xasprintf("no virtualization indicators found — this looks like bare metal");
    return VMGUARD_BARE_METAL;
}

bool vm_guard_allow(char **reason)
{
    VmGuardResult r = vm_guard_check(reason);
    if (r == VMGUARD_BARE_METAL) {
        LOG_ERR("SAFETY REFUSAL: Lingua phase 1 is VM-only.");
        LOG_ERR("This machine does not appear to be a virtual machine and the");
        LOG_ERR("installer will not touch its disks. If you REALLY know what you");
        LOG_ERR("are doing (development!), set LINGUA_UNSAFE=1 in the environment.");
        return false;
    }
    if (r == VMGUARD_OVERRIDDEN)
        LOG_WARN("LINGUA_UNSAFE=1 override active — bare-metal disk access permitted");
    return true;
}

bool sys_is_live_iso(void)
{
    /* booted from our live ISO: the marker file baked into the image */
    return path_exists("/run/lingua-live");
}

bool sys_has_internet(void)
{
    /* network install is mandatory, so verify before starting */
    char *out = run_capture((char *[]){ "curl", "-sS", "--max-time", "8", "-o", "/dev/null",
                                        "-w", "%{http_code}",
                                        "https://cdn.kernel.org/robots.txt", NULL });
    bool ok = out && strstr(out, "200");
    free(out);
    if (!ok) {
        out = run_capture((char *[]){ "curl", "-sS", "--max-time", "8", "-o", "/dev/null",
                                      "-w", "%{http_code}",
                                      "http://deb.debian.org/", NULL });
        ok = out && strstr(out, "200");
        free(out);
    }
    return ok;
}

const char *sys_arch(void)
{
#if defined(__x86_64__)
    return "x86_64";
#elif defined(__aarch64__)
    return "aarch64";
#else
    return "unknown";
#endif
}
