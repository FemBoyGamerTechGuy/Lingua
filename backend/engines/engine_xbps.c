/*
 * engine_xbps.c — Void Linux installer engine.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tool: xbps-install from the static xbps bundle shipped on the ISO
 * (xbps-static-*.x86_64-musl.tar.xz), installing into the mounted target
 * with -r <target> — no chroot needed for package operations.
 *
 * Flow: xbps-install -Sy base-system -> repos (void-repo-nonfree...) ->
 *   kernel + NVIDIA -> DE -> config (Void uses runit; services via ln)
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

const char *xbps_arch_name(const char *profile_arch)
{
    /* xbps static binaries need XBPS_ARCH to pick the repository layout
     * (x86_64 / aarch64). Without it every xbps call fails with
     * "unk[nown] architecture" — this bit us on the real Debian run. */
    if (profile_arch && str_ieq(profile_arch, "aarch64"))
        return "aarch64";
    return "x86_64";
}

const char *xbps_env_assignment(const char *profile_arch)
{
    static char env_buf[32];
    snprintf(env_buf, sizeof env_buf, "XBPS_ARCH=%s",
             xbps_arch_name(profile_arch));
    return env_buf;
}

bool engine_xbps_install(const LinguaProfile *p, const Disk *disk, char **err)
{
    (void)disk;
    const DistroInfo *d = catalog_distro(p->distro);
    if (!d) { *err = xasprintf("unknown distro"); return false; }

    if (!engine_chroot_ok(LINGUA_TARGET, err)) return false;

    /* xbps static binary unpacked by the ISO build at /usr/local/bin/ */
    const char *xbps = "/usr/local/bin/xbps-install.static";
    if (!path_exists(xbps))
        xbps = "xbps-install";   /* fall back to PATH (host tool) */

    /* ---- 1. base system ---- */
    LOG_STEP("Bootstrapping Void Linux (xbps, base-system)");
    Argv a;
    /* XBPS_ARCH on EVERY xbps call: the static binary is musl-linked
     * and self-contained, so it cannot infer the target architecture
     * from the host glibc; without the env it looks at the wrong
     * repository layout. env(1) prefixes the assignment. */
    argv_init(&a, "env", xbps_env_assignment(p->arch), (char *)xbps,
              "-Sy", "-r", (char *)LINGUA_TARGET, "-R", NULL);
    if (str_ieq(p->arch, "aarch64"))
        argv_add(&a, "https://repo-default.voidlinux.org/current/aarch64");
    else
        argv_add(&a, "https://repo-default.voidlinux.org/current");
    argv_add(&a, "base-system");
    if (p->ssh_enabled) argv_add(&a, "openssh");
    if (p->encrypt) argv_add(&a, "cryptsetup");
    if (p->use_lvm) argv_add(&a, "lvm2");
    if (p->btrfs_subvols) argv_add(&a, "btrfs-progs");
    char *out = NULL;
    int rc = run_argv(a.v, &out);
    argv_free(&a);
    if (rc != 0) {
        *err = xasprintf("xbps base-system install failed (exit %d):\n%s",
                         rc, out ? out : "");
        free(out);
        return false;
    }
    free(out);

    if (!engine_write_resolv_conf(err)) return false;

    /* ---- 2. repos (void-repo-nonfree etc.) ---- */
    if (!engine_configure_repos(p, err)) return false;

    /* ---- 3. NVIDIA + desktop ---- */
    if (!engine_install_nvidia(p, err)) return false;
    if (!engine_install_desktop(p, err)) return false;

    /* ---- 4. localization ---- */
    if (!engine_set_timezone(p, err)) return false;

    /* Void: glibc locales need /etc/default/libc-locales + xbps-reconfigure */
    char *lp = xasprintf("%s/etc/default/libc-locales", LINGUA_TARGET);
    char *lc = read_file_all(lp, NULL);
    if (lc) {
        char *needle = xasprintf("#%s", p->locale);
        char *fixed = str_replace_all(lc, needle, p->locale);
        free(needle);
        free(lc);
        write_file_atomic(lp, fixed, strlen(fixed));
        free(fixed);
        Argv xr;
        argv_init(&xr, "chroot", (char *)LINGUA_TARGET, "env",
                  xbps_env_assignment(p->arch), "xbps-reconfigure", "-a", NULL);
        run_argv(xr.v, NULL);
        argv_free(&xr);
    }
    free(lp);

    if (!engine_set_hostname(p, err)) return false;

    /* ---- 5. accounts ---- */
    if (!account_setup_chroot(p, LINGUA_TARGET, err)) return false;
    if (p->set_root_password) {
        Argv rm;
        argv_init(&rm, "usermod", "-p", p->root_password_hash, "root", NULL);
        chroot_run(LINGUA_TARGET, rm.v, NULL);
        argv_free(&rm);
    }

    /* runit services: enable the display manager + sshd via runsvdir links */
    const DeChoice *de = catalog_de_for(p->distro, p->desktop);
    if (de && !str_ieq(de->display_manager, "none")) {
        char *dir = xasprintf("%s/etc/runit/runsvdir/default", LINGUA_TARGET);
        mkdir_p(dir);
        free(dir);
        char *src_full = xasprintf("%s/etc/sv/%s", LINGUA_TARGET, de->display_manager);
        char *lnk_dst = xasprintf("%s/etc/runit/runsvdir/default/%s",
                                  LINGUA_TARGET, de->display_manager);
        Argv ln;
        argv_init(&ln, "ln", "-sfn", src_full, lnk_dst, NULL);
        run_argv(ln.v, NULL);
        argv_free(&ln);
        free(src_full);
        free(lnk_dst);
    }
    if (p->ssh_enabled) {
        char *dir = xasprintf("%s/etc/runit/runsvdir/default", LINGUA_TARGET);
        mkdir_p(dir);
        free(dir);
        char *src = xasprintf("%s/etc/sv/sshd", LINGUA_TARGET);
        char *dst = xasprintf("%s/etc/runit/runsvdir/default/sshd", LINGUA_TARGET);
        Argv ln;
        argv_init(&ln, "ln", "-sfn", src, dst, NULL);
        run_argv(ln.v, NULL);
        argv_free(&ln);
        free(src);
        free(dst);
    }

    /* dracut initramfs */
    Argv dr;
    argv_init(&dr, "chroot", (char *)LINGUA_TARGET, "env",
              xbps_env_assignment(p->arch), "xbps-reconfigure", "-f", "linux", NULL);
    run_argv(dr.v, NULL);
    argv_free(&dr);

    if (!privilege_apply_chroot(p, err)) return false;

    LOG_STEP("Void Linux install completed");
    return true;
}
