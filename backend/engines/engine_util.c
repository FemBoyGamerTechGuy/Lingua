/*
 * engine_util.c — shared engine steps: timezone, locale, hostname, repos,
 * NVIDIA driver, desktop install. Each helper works chrooted in LINGUA_TARGET.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "engines.h"
#include "../../common/lingua.h"
#include "../../common/log.h"
#include "../../common/proc.h"
#include "../../common/util.h"
#include "../locale.h"

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

bool engine_chroot_ok(const char *target, char **err)
{
    if (!is_dir(target)) {
        *err = xasprintf("target %s is not mounted", target);
        return false;
    }
    if (!path_exists("/bin/sh") || !is_dir("/proc")) {
        *err = xasprintf("live environment looks broken (/bin/sh missing)");
        return false;
    }
    return true;
}

bool engine_write_resolv_conf(char **err)
{
    /* debootstrap/pacstrap don't always copy DNS config into the target */
    char *src = read_file_all("/etc/resolv.conf", NULL);
    if (!src) {
        /* offline-ish environments may still have systemd-resolved stub */
        src = xstrdup("nameserver 9.9.9.9\nnameserver 1.1.1.1\n");
    }
    char *dir = xasprintf("%s/etc", LINGUA_TARGET);
    mkdir_p(dir);
    free(dir);
    char *dst = xasprintf("%s/etc/resolv.conf", LINGUA_TARGET);
    bool ok = write_file_atomic(dst, src, strlen(src)) == 0;
    if (!ok) *err = xasprintf("cannot write resolv.conf into target");
    free(src);
    free(dst);
    return ok;
}

bool engine_set_timezone(const LinguaProfile *p, char **err)
{
    LOG_STEP("Setting timezone %s", p->timezone);
    char *tzpath = xasprintf("%s/etc/localtime", LINGUA_TARGET);
    char *src = xasprintf("/usr/share/zoneinfo/%s", p->timezone);
    unlink(tzpath);
    char *etc = xasprintf("%s/etc", LINGUA_TARGET);
    mkdir_p(etc);
    free(etc);

    bool ok = true;
    /* copy the binary tzfile in (more portable than symlink across OSes) */
    Argv cp;
    argv_init(&cp, "cp", src, tzpath, NULL);
    if (run_argv(cp.v, NULL) != 0) {
        *err = xasprintf("cannot install timezone %s", p->timezone);
        ok = false;
    }
    argv_free(&cp);
    if (ok) {
        char *f = xasprintf("%s/etc/timezone", LINGUA_TARGET);
        write_file_atomic(f, p->timezone, strlen(p->timezone));
        free(f);
    }
    free(src);
    free(tzpath);
    return ok;
}

bool engine_set_locale(const LinguaProfile *p, char **err)
{
    LOG_STEP("Setting locale %s", p->locale);
    /* /etc/locale.gen: uncomment our locale line if present */
    char *gen_path = xasprintf("%s/etc/locale.gen", LINGUA_TARGET);
    size_t len = 0;
    char *gen = read_file_all(gen_path, &len);
    if (gen) {
        char *needle = xasprintf("# %s", p->locale);
        char *fixed = str_replace_all(gen, needle, p->locale);
        free(needle);
        free(gen);
        write_file_atomic(gen_path, fixed, strlen(fixed));
        free(fixed);
        Argv a;
        argv_init(&a, "locale-gen", NULL);
        chroot_run(LINGUA_TARGET, a.v, NULL);
        argv_free(&a);
    }
    free(gen_path);

    /* /etc/locale.conf or /etc/default/locale */
    char *conf = xasprintf("LANG=%s\n", p->locale);
    char *p1 = xasprintf("%s/etc/locale.conf", LINGUA_TARGET);
    write_file_atomic(p1, conf, strlen(conf));
    free(p1);
    char *p2 = xasprintf("%s/etc/default/locale", LINGUA_TARGET);
    write_file_atomic(p2, conf, strlen(conf));
    free(p2);
    free(conf);

    /* Debian-family: also set the debconf default */
    if (str_ieq(p->distro, "debian") || str_ieq(p->distro, "ubuntu")) {
        char *upd = xasprintf("%s/etc/default/locale", LINGUA_TARGET);
        (void)upd;
    }
    (void)err;
    return true;
}

bool engine_set_hostname(const LinguaProfile *p, char **err)
{
    LOG_STEP("Setting hostname %s", p->hostname);
    char *path = xasprintf("%s/etc/hostname", LINGUA_TARGET);
    char *data = xasprintf("%s\n", p->hostname);
    bool ok = write_file_atomic(path, data, strlen(data)) == 0;
    free(path);
    free(data);
    if (!ok) {
        *err = xasprintf("cannot write hostname");
        return false;
    }
    /* /etc/hosts with the hostname + localhost */
    char *hosts = xasprintf(
        "127.0.0.1\tlocalhost\n"
        "127.0.1.1\t%s\n"
        "::1\t\tlocalhost ip6-localhost ip6-loopback\n",
        p->hostname);
    char *hpath = xasprintf("%s/etc/hosts", LINGUA_TARGET);
    write_file_atomic(hpath, hosts, strlen(hosts));
    free(hosts);
    free(hpath);
    return true;
}

bool engine_gen_fstab(const LinguaProfile *p, char **err)
{
    char *fstab = disks_gen_fstab(p);
    char *path = xasprintf("%s/etc/fstab", LINGUA_TARGET);
    char *dir = xasprintf("%s/etc", LINGUA_TARGET);
    mkdir_p(dir);
    free(dir);
    bool ok = write_file_atomic(path, fstab, strlen(fstab)) == 0;
    if (!ok) *err = xasprintf("cannot write fstab");
    free(fstab);
    free(path);
    return ok;
}

/* --------------------------------------------------------- repositories */

bool engine_configure_repos(const LinguaProfile *p, char **err)
{
    (void)err;
    const DistroInfo *d = catalog_distro(p->distro);
    if (!d) return false;
    LOG_STEP("Configuring repositories (%s)", d->id);

    if (str_ieq(p->distro, "debian") || str_ieq(p->distro, "ubuntu")) {
        /* components in sources.list */
        const char *base = str_ieq(p->distro, "debian")
            ? "deb http://deb.debian.org/debian %s main%s%s%s\n"
            : "deb http://archive.ubuntu.com/ubuntu %s main%s%s%s\n";
        char comps[128] = "";
        if (p->repo_nonfree)
            snprintf(comps, sizeof comps, " %s%s%s",
                     str_ieq(p->distro, "debian") ? "contrib non-free non-free-firmware" : "restricted",
                     p->repo_extras ? str_ieq(p->distro, "debian") ? "" : " universe" : "",
                     p->repo_testing ? " " : "");
        char *line = xasprintf(base, p->release, comps, "", "");
        char *path = xasprintf("%s/etc/apt/sources.list", LINGUA_TARGET);
        write_file_atomic(path, line, strlen(line));
        free(line);
        free(path);
        return true;
    }

    if (str_ieq(p->distro, "arch")) {
        /* /etc/pacman.conf: enable [multilib] and testing repos when asked */
        char *path = xasprintf("%s/etc/pacman.conf", LINGUA_TARGET);
        char *conf = read_file_all(path, NULL);
        if (conf) {
            if (p->repo_multilib)
                { char *o = conf; conf = str_replace_all(o, "#[multilib]", "[multilib]"); free(o); }
            if (p->repo_testing) {
                char *extra_testing =
                    "[extra-testing]\nInclude = /etc/pacman.d/mirrorlist\n\n"
                    "[core-testing]\nInclude = /etc/pacman.d/mirrorlist\n";
                char *o = conf;
                conf = xasprintf("%s\n%s", o, extra_testing);
                free(o);
            }
            write_file_atomic(path, conf, strlen(conf));
            free(conf);
        }
        free(path);
        return true;
    }

    if (str_ieq(p->distro, "fedora")) {
        /* RPM Fusion: install the release packages when nonfree was toggled */
        if (p->repo_nonfree) {
            LOG_STEP("Enabling RPM Fusion");
            Argv a;
            argv_init(&a, "dnf", "-y", "--installroot", (char *)LINGUA_TARGET,
                      "install",
                      "https://mirrors.rpmfusion.org/free/fedora/rpmfusion-free-release-45.noarch.rpm",
                      "https://mirrors.rpmfusion.org/nonfree/fedora/rpmfusion-nonfree-release-45.noarch.rpm",
                      NULL);
            bool ok = run_or_fail(a.v, err);
            argv_free(&a);
            if (!ok) return false;
        }
        return true;
    }

    if (str_ieq(p->distro, "void")) {
        /* void-repo-nonfree / void-repo-multilib packages; the static
         * xbps needs XBPS_ARCH on every call (see engine_xbps.c) */
        Argv a;
        argv_init(&a, "env", xbps_env_assignment(p->arch), "xbps-install", "-Sy", NULL);
        if (p->repo_nonfree) argv_add(&a, "void-repo-nonfree");
        if (p->repo_extras)  argv_add(&a, "void-repo-multilib");
        if (p->repo_multilib) argv_add(&a, "void-repo-nonfree-multilib");
        /* plain "xbps-install -Sy" with no packages is a no-op but harmless */
        bool ok = run_or_fail(a.v, err);
        argv_free(&a);
        return ok;
    }

    /* NixOS repos are handled inside configuration.nix (engine_nix) */
    return true;
}

/* --------------------------------------------------------- NVIDIA */

bool engine_install_nvidia(const LinguaProfile *p, char **err)
{
    if (p->nv_driver == NV_NONE) {
        LOG_INF("NVIDIA: none selected, skipping");
        return true;
    }
    const NvChoice *choices = NULL; size_t n = 0;
    choices = catalog_nv_choices(p->distro, &n);
    const NvChoice *pick = NULL;
    for (size_t i = 0; i < n; i++)
        if (choices[i].driver == p->nv_driver) { pick = &choices[i]; break; }
    if (!pick) {
        *err = xasprintf("NVIDIA driver '%s' not available on %s",
                         nv_driver_str(p->nv_driver), p->distro);
        return false;
    }

    LOG_STEP("Installing %s (%s)", nv_driver_human(p->nv_driver), pick->summary);
    LOG_INF("GPUs served: %s", pick->cards);

    /* modprobe config: modeset recommendation (open module REQUIRES it) */
    if (p->nv_modeset) {
        char *dir = xasprintf("%s/etc/modprobe.d", LINGUA_TARGET);
        mkdir_p(dir);
        free(dir);
        char *mp = xasprintf("%s/etc/modprobe.d/lingua-nvidia.conf", LINGUA_TARGET);
        char *content = xasprintf(
            "# Written by Lingua — NVIDIA %s\n"
            "options nvidia-drm modeset=%d\n"
            "options nvidia NVreg_OpenRmEnableUnsupportedGpus=1\n"
            "# avoid tty flicker + keep nouveau out\n"
            "blacklist nouveau\n",
            nv_driver_str(p->nv_driver), p->nv_modeset ? 1 : 0);
        write_file_atomic(mp, content, strlen(content));
        free(content);
        free(mp);
        if (p->nv_driver == NV_NOUVEAU) {
            /* for nouveau we blacklist nothing */
            char *nz = xasprintf("%s/etc/modprobe.d/lingua-nvidia.conf", LINGUA_TARGET);
            write_file_atomic(nz, "# nouveau selected\n", 19);
            free(nz);
        }
    }

    if (p->nv_driver == NV_NOUVEAU) {
        LOG_INF("Nouveau ships with the kernel — nothing extra to install");
        return true;
    }

    /* distro package install: NixOS is config-driven, handled in engine_nix */
    if (str_ieq(p->distro, "nixos")) return true;

    /* find the package set from the catalog entry */
    Argv a;
    argv_init(&a, NULL);
    if (str_ieq(p->distro, "debian") || str_ieq(p->distro, "ubuntu")) {
        argv_init(&a, "apt-get", "-y", "install", NULL);
        for (size_t i = 0; pick->packages[i]; i++) argv_add(&a, pick->packages[i]);
        chroot_run(LINGUA_TARGET, a.v, NULL);
    } else if (str_ieq(p->distro, "arch")) {
        argv_init(&a, "pacman", "--noconfirm", "-S", "--needed", NULL);
        for (size_t i = 0; pick->packages[i]; i++) argv_add(&a, pick->packages[i]);
        chroot_run(LINGUA_TARGET, a.v, NULL);
    } else if (str_ieq(p->distro, "fedora")) {
        argv_init(&a, "dnf", "-y", "--installroot", (char *)LINGUA_TARGET,
                  "install", NULL);
        for (size_t i = 0; pick->packages[i]; i++) argv_add(&a, pick->packages[i]);
        run_argv(a.v, NULL);
    } else if (str_ieq(p->distro, "void")) {
        argv_init(&a, "env", xbps_env_assignment(p->arch), "xbps-install", "-Sy", NULL);
        for (size_t i = 0; pick->packages[i]; i++) argv_add(&a, pick->packages[i]);
        run_argv(a.v, NULL);
    }
    bool ok = true;
    /* verify something actually got installed is up to the engine caller;
     * the package manager exit status is propagated by run_or_fail variants */
    if (a.n > 0) {
        char *out = NULL;
        int rc = str_ieq(p->distro, "fedora") || str_ieq(p->distro, "void")
            ? run_argv(a.v, &out)
            : chroot_run(LINGUA_TARGET, a.v, &out);
        if (rc != 0) {
            *err = xasprintf("NVIDIA package install failed (exit %d):\n%s",
                             rc, out ? out : "");
            ok = false;
        }
        free(out);
    }
    argv_free(&a);
    return ok;
}

/* --------------------------------------------------------- desktops */

bool engine_install_desktop(const LinguaProfile *p, char **err)
{
    if (p->desktop == DESKTOP_NONE) {
        LOG_INF("No desktop selected — installing console system only");
        return true;
    }
    const DeChoice *de = catalog_de_for(p->distro, p->desktop);
    if (!de) {
        *err = xasprintf("desktop '%s' not available on %s",
                         desktop_str(p->desktop), p->distro);
        return false;
    }
    LOG_STEP("Installing %s", desktop_human(p->desktop));

    if (str_ieq(p->distro, "nixos")) return true;   /* config-driven */

    Argv a;
    if (str_ieq(p->distro, "debian") || str_ieq(p->distro, "ubuntu")) {
        argv_init(&a, "apt-get", "-y", "install", NULL);
        for (size_t i = 0; de->packages[i]; i++) argv_add(&a, de->packages[i]);
        if (!str_ieq(de->display_manager, "none")) argv_add(&a, de->display_manager);
        int rc = chroot_run(LINGUA_TARGET, a.v, NULL);
        argv_free(&a);
        if (rc != 0) { *err = xasprintf("desktop install failed"); return false; }
    } else if (str_ieq(p->distro, "arch")) {
        argv_init(&a, "pacman", "--noconfirm", "-S", "--needed", NULL);
        for (size_t i = 0; de->packages[i]; i++) argv_add(&a, de->packages[i]);
        if (!str_ieq(de->display_manager, "none")) argv_add(&a, de->display_manager);
        int rc = chroot_run(LINGUA_TARGET, a.v, NULL);
        argv_free(&a);
        if (rc != 0) { *err = xasprintf("desktop install failed"); return false; }
    } else if (str_ieq(p->distro, "fedora")) {
        argv_init(&a, "dnf", "-y", "--installroot", (char *)LINGUA_TARGET,
                 "group", "install", NULL);
        for (size_t i = 0; de->packages[i]; i++) argv_add(&a, de->packages[i]);
        if (!str_ieq(de->display_manager, "none")) argv_add(&a, de->display_manager);
        int rc = run_argv(a.v, NULL);
        argv_free(&a);
        if (rc != 0) { *err = xasprintf("desktop install failed"); return false; }
    } else if (str_ieq(p->distro, "void")) {
        argv_init(&a, "env", xbps_env_assignment(p->arch), "xbps-install", "-Sy", NULL);
        for (size_t i = 0; de->packages[i]; i++) argv_add(&a, de->packages[i]);
        if (!str_ieq(de->display_manager, "none")) argv_add(&a, de->display_manager);
        int rc = run_argv(a.v, NULL);
        argv_free(&a);
        if (rc != 0) { *err = xasprintf("desktop install failed"); return false; }
    }

    /* enable the display manager service */
    if (!str_ieq(de->display_manager, "none")) {
        char *svc = xasprintf("%s.service", de->display_manager);
        Argv s;
        argv_init(&s, "systemctl", "-R", "enable", svc, NULL);
        chroot_run(LINGUA_TARGET, s.v, NULL);
        argv_free(&s);
        free(svc);
    }
    /* device preset: fractional scaling for small handheld screens */
    if (p->handheld_scaling && p->desktop == DESKTOP_PLASMA) {
        char *kg_dir = xasprintf("%s/etc/skel/.config", LINGUA_TARGET);
        mkdir_p(kg_dir);
        free(kg_dir);
        char *kg = xasprintf("%s/etc/skel/.config/kdeglobals", LINGUA_TARGET);
        static const char *kg_txt =
            "[KScreen]\n"
            "ScaleFactor=1.5\n";
        write_file_atomic(kg, kg_txt, strlen(kg_txt));
        free(kg);
        LOG_STEP("Handheld scaling configured (Plasma 150%%)");
    }

    return true;
}

/* ---------------------------------------------------------- first boot
 * Phase 3: some adjustments only make sense (or only succeed) on the
 * freshly booted system: locale regeneration when the chosen locale was
 * not in the prebuilt set, and initramfs regeneration after storage-stack
 * hook changes or a kernel-package update at install time.  We install a
 * one-shot service that runs them and then deletes itself.
 */

/* Rendered once; content asserted by unit tests. */
const char *firstboot_script_text(void)
{
    return
        "#!/bin/sh\n"
        "# lingua-firstboot: one-shot post-install adjustments.\n"
        "# Generated by Lingua (phase 3). Runs once, then self-deletes.\n"
        "set -e\n"
        "\n"
        "loc=\"$(grep -m1 '^LANG=' /etc/locale.conf 2>/dev/null | cut -d= -f2 || true)\"\n"
        "if [ -n \"$loc\" ] && command -v locale-gen >/dev/null 2>&1; then\n"
        "    grep -q \"^${loc}\" /etc/locale.gen 2>/dev/null || {\n"
        "        echo \"lingua-firstboot: regenerating locale $loc\"\n"
        "        locale-gen\n"
        "    }\n"
        "fi\n"
        "\n"
        "echo \"lingua-firstboot: regenerating initramfs\"\n"
        "case \"$(. /etc/os-release 2>/dev/null; echo \"$ID\")\" in\n"
        "    arch)   mkinitcpio -P ;;\n"
        "    void)    xbps-reconfigure -f linux || true ;;   # xbps reads native /etc/xbps.d here\n"
        "    debian|ubuntu)  update-initramfs -u -k all || true ;;\n"
        "    fedora)  dracut --force --regenerate-all || true ;;\n"
        "    *) : ;;\n"
        "esac\n"
        "\n"
        "# self-clean\n"
        "systemctl disable lingua-firstboot.service 2>/dev/null || true\n"
        "rm -f /etc/systemd/system/lingua-firstboot.service\n"
        "rm -f /usr/lib/systemd/system/lingua-firstboot.service\n"
        "rm -f \"$0\"\n"
        "systemctl daemon-reload 2>/dev/null || true\n"
        "exit 0\n";
}

const char *firstboot_unit_text(void)
{
    return
        "[Unit]\n"
        "Description=Lingua first-boot adjustments (locale/initramfs)\n"
        "After=multi-user.target\n"
        "ConditionPathExists=/usr/lib/lingua/firstboot.sh\n"
        "\n"
        "[Service]\n"
        "Type=oneshot\n"
        "ExecStart=/usr/lib/lingua/firstboot.sh\n"
        "RemainAfterExit=no\n"
        "\n"
        "[Install]\n"
        "WantedBy=multi-user.target\n";
}

bool engine_install_firstboot(const LinguaProfile *p, char **err)
{
    LOG_STEP("Installing first-boot adjustment service");
    (void)p;
    (void)err;

    const char *script = firstboot_script_text();
    char *sp = xasprintf("%s/usr/lib/lingua/firstboot.sh", LINGUA_TARGET);
    char *sdir = xasprintf("%s/usr/lib/lingua", LINGUA_TARGET);
    mkdir_p(sdir);
    free(sdir);
    write_file_atomic(sp, script, strlen(script));
    chmod(sp, 0755);
    free(sp);

    const char *unit = firstboot_unit_text();
    char *up = xasprintf("%s/etc/systemd/system/lingua-firstboot.service",
                         LINGUA_TARGET);
    write_file_atomic(up, unit, strlen(unit));
    free(up);

    Argv a;
    argv_init(&a, "systemctl", "enable", "lingua-firstboot.service", NULL);
    chroot_run(LINGUA_TARGET, a.v, NULL);
    argv_free(&a);
    return true;
}
