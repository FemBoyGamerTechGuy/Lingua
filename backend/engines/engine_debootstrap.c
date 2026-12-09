/*
 * engine_debootstrap.c — Debian + Ubuntu installer engine.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tool: debootstrap (bundled on the ISO), installs from the network.
 *
 * Flow: debootstrap --include=<essentials> <suite> <target> <mirror>
 *   -> copy resolv.conf, mount proc/sys/dev
 *   -> sources.list with the profile's component selection
 *   -> apt update + full-upgrade (point release freshness)
 *   -> linux-image (distro kernel; profile->kernel can pin a flavor)
 *   -> NVIDIA, desktop, accounts, fstab, bootloader hooks
 */
#include "engines.h"
#include "../privilege.h"
#include "../mirrors.h"
#include "../../common/lingua.h"
#include "../locale.h"
#include "../../common/log.h"
#include "../../common/proc.h"
#include "../../common/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool engine_debootstrap_install(const LinguaProfile *p, const Disk *disk, char **err)
{
    (void)disk;
    const DistroInfo *d = catalog_distro(p->distro);
    if (!d) { *err = xasprintf("unknown distro"); return false; }

    if (!engine_chroot_ok(LINGUA_TARGET, err)) return false;

    /* ---- 1. debootstrap the base system ---- */
    LOG_STEP("Bootstrapping %s %s (debootstrap)", p->distro, p->release);

    /* Which extra packages to pull in during the first stage */
    char includes[512] =
        "apt,apt-utils,bash-completion,nano,sudo,systemd,systemd-sysv,"
        "locales,console-setup,dbus,iproute2,iputils-ping,dhcpcd,"
        "ca-certificates,curl,less,man-db";

    Argv a;
    argv_init(&a, "debootstrap",
              "--variant=minbase",
              "--include", includes,
              NULL);
    if (str_ieq(p->arch, "aarch64")) argv_add(&a, "--arch=arm64");
    argv_add(&a, p->release);
    argv_add(&a, (char *)LINGUA_TARGET);
    {
        char *eff = mirrors_effective(p->distro, p->mirror, p->arch);
        argv_add(&a, eff);
        free(eff);
    }
    char *out = NULL;
    int rc = run_argv(a.v, &out);
    argv_free(&a);
    if (rc != 0) {
        *err = xasprintf("debootstrap failed (exit %d):\n%s", rc, out ? out : "");
        free(out);
        return false;
    }
    free(out);

    if (!engine_write_resolv_conf(err)) return false;

    /* ---- 2. sources.list with profile components ---- */
    if (!engine_configure_repos(p, err)) return false;

    /* ---- 3. apt update + upgrade + kernel + basics ---- */
    LOG_STEP("Updating package lists and installing base packages");
    Argv upd;
    argv_init(&upd, "apt-get", "update", NULL);
    rc = chroot_run(LINGUA_TARGET, upd.v, NULL);
    argv_free(&upd);
    if (rc != 0) { *err = xasprintf("apt update failed"); return false; }

    Argv upg;
    argv_init(&upg, "apt-get", "-y", "full-upgrade", NULL);
    chroot_run(LINGUA_TARGET, upg.v, NULL);
    argv_free(&upg);

    LOG_STEP("Installing kernel and base system");
    Argv base;
    argv_init(&base, "apt-get", "-y", "install", NULL);
    if (str_ieq(p->distro, "debian"))
        argv_add(&base, "linux-image-amd64");
    else
        argv_add(&base, "linux-image-generic");
    argv_add(&base, "initramfs-tools");
    argv_add(&base, "linux-firmware");
    rc = chroot_run(LINGUA_TARGET, base.v, NULL);
    argv_free(&base);
    if (rc != 0) { *err = xasprintf("kernel install failed"); return false; }

    /* CPU-specific microcode */
    bool is_amd = false;
    {
        char *cpu = read_file_all("/proc/cpuinfo", NULL);
        if (cpu && (strstr(cpu, "AuthenticAMD") || strstr(cpu, "HygonGenuine")))
            is_amd = true;
        free(cpu);
    }
    Argv ucode;
    argv_init(&ucode, "apt-get", "-y", "install", NULL);
    if (is_amd) argv_add(&ucode, "amd64-microcode");
    else        argv_add(&ucode, "intel-microcode");
    if (p->ssh_enabled) argv_add(&ucode, "openssh-server");
    argv_add(&ucode, "cryptsetup");
    argv_add(&ucode, "btrfs-progs");
    if (p->encrypt) argv_add(&ucode, "cryptsetup-initramfs");
    if (p->use_lvm) argv_add(&ucode, "lvm2");
    argv_add(&ucode, "dosfstools");
    argv_add(&ucode, "efibootmgr");
    argv_add(&ucode, "grub2-common");
    rc = chroot_run(LINGUA_TARGET, ucode.v, NULL);
    argv_free(&ucode);
    if (rc != 0) { *err = xasprintf("base packages install failed"); return false; }

    /* ---- 4. NVIDIA + desktop ---- */
    if (!engine_install_nvidia(p, err)) return false;
    if (!engine_install_desktop(p, err)) return false;

    /* ---- 5. localization ---- */
    if (!engine_set_timezone(p, err)) return false;
    if (!engine_set_locale(p, err)) return false;
    if (!engine_set_hostname(p, err)) return false;

    /* ---- 6. accounts ---- */
    if (!account_setup_chroot(p, LINGUA_TARGET, err)) return false;

    if (p->set_root_password) {
        /* usermod -p sets the hashed password without exposing plaintext */
        Argv rm;
        argv_init(&rm, "usermod", "-p", p->root_password_hash, "root", NULL);
        chroot_run(LINGUA_TARGET, rm.v, NULL);
        argv_free(&rm);
    }

    if (!privilege_apply_chroot(p, err)) return false;

    engine_install_firstboot(p, err);

    LOG_STEP("Debian-family install completed");
    return true;
}
