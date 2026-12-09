/*
 * engine_dnf.c — Fedora installer engine.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tool: dnf5 (bundled on the ISO) installing from the Everything tree of
 * the chosen Fedora release over the network.
 *
 * Flow: dnf --installroot install @core -> repos (RPM Fusion if toggled)
 *   -> kernel -> NVIDIA -> desktop group -> config via chroot
 */
#include "engines.h"
#include "../privilege.h"
#include "../../common/lingua.h"
#include "../locale.h"
#include "../../common/log.h"
#include "../../common/proc.h"
#include "../../common/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *release_url(const LinguaProfile *p)
{
    static char buf[512];
    snprintf(buf, sizeof buf,
             "https://dl.fedoraproject.org/pub/fedora/linux/releases/%s/Everything/x86_64/os/",
             p->release);
    return buf;
}

bool engine_dnf_install(const LinguaProfile *p, const Disk *disk, char **err)
{
    (void)disk;
    const DistroInfo *d = catalog_distro(p->distro);
    if (!d) { *err = xasprintf("unknown distro"); return false; }

    if (!engine_chroot_ok(LINGUA_TARGET, err)) return false;

    /* ---- 1. base system via dnf installroot ---- */
    LOG_STEP("Bootstrapping Fedora %s (dnf, Everything tree)", p->release);
    Argv a;
    argv_init(&a, "dnf", "-y", "--installroot", (char *)LINGUA_TARGET,
              "--releasever", (char *)p->release,
              "--setopt=install_weak_deps=False",
              "--repofrompath=installmedia," "https://dl.fedoraproject.org/pub/fedora/linux/releases/%s/Everything/x86_64/os/",
              NULL);
    /* replace the URL placeholder with the release */
    free(a.v[7]);
    a.v[7] = xasprintf("installmedia,%s", release_url(p));
    argv_add(&a, "install");
    argv_add(&a, "@core");
    argv_add(&a, "kernel");
    argv_add(&a, "kernel-modules");
    argv_add(&a, "linux-firmware");
    if (p->ssh_enabled) argv_add(&a, "openssh-server");
    if (p->encrypt) argv_add(&a, "cryptsetup");
    if (p->use_lvm) argv_add(&a, "lvm2");
    if (p->btrfs_subvols) argv_add(&a, "btrfs-progs");
    argv_add(&a, "btrfs-progs");
    argv_add(&a, "dosfstools");
    char *out = NULL;
    int rc = run_argv(a.v, &out);
    argv_free(&a);
    if (rc != 0) {
        *err = xasprintf("dnf bootstrap failed (exit %d):\n%s", rc, out ? out : "");
        free(out);
        return false;
    }
    free(out);

    if (!engine_write_resolv_conf(err)) return false;

    /* ---- 2. repos (RPM Fusion when enabled) ---- */
    if (!engine_configure_repos(p, err)) return false;

    /* ---- 3. NVIDIA + desktop ---- */
    if (!engine_install_nvidia(p, err)) return false;
    if (!engine_install_desktop(p, err)) return false;

    /* ---- 4. localization (chroot) ---- */
    if (!engine_set_timezone(p, err)) return false;
    if (!engine_set_locale(p, err)) return false;
    if (!engine_set_hostname(p, err)) return false;

    /* ---- 5. accounts ---- */
    if (!account_setup_chroot(p, LINGUA_TARGET, err)) return false;
    if (p->set_root_password) {
        Argv rm;
        argv_init(&rm, "usermod", "-p", p->root_password_hash, "root", NULL);
        chroot_run(LINGUA_TARGET, rm.v, NULL);
        argv_free(&rm);
    }

    /* firstboot disabled: the installer already created the user */
    char *fb = xasprintf("%s/etc/sysconfig/firstboot", LINGUA_TARGET);
    write_file_atomic(fb, "RUN_FIRSTBOOT=NO\n", 16);
    free(fb);

    if (!privilege_apply_chroot(p, err)) return false;

    engine_install_firstboot(p, err);

    LOG_STEP("Fedora install completed");
    return true;
}
