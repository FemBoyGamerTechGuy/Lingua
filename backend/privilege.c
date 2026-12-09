/*
 * privilege.c — sudo/doas/none setup, per distro, validated configs.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "privilege.h"
#include "catalog.h"
#include "engines.h"
#include "lingua.h"
#include "log.h"
#include "proc.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *privilege_package(const char *distro, EscTool tool)
{
    if (tool == ESC_NONE) return NULL;
    if (str_ieq(distro, "nixos")) return NULL;    /* declarative: no packages */
    if (tool == ESC_SUDO) {
        /* every non-NixOS distro ships "sudo" */
        return "sudo";
    }
    /* doas: distro packages differ */
    if (str_ieq(distro, "arch"))   return "opendoas";   /* community repo */
    if (str_ieq(distro, "void"))   return "opendoas";
    if (str_ieq(distro, "fedora")) return "opendoas";
    if (str_ieq(distro, "debian") || str_ieq(distro, "ubuntu"))
        return "doas";                                /* 'doas' package (opendoas) */
    if (str_ieq(distro, "nixos"))  return NULL;        /* declarative */
    return "opendoas";
}

const char *privilege_group(const char *distro)
{
    if (str_ieq(distro, "debian") || str_ieq(distro, "ubuntu"))
        return "sudo";
    return "wheel";    /* arch, fedora, void, nixos
                          (void's wheel is the convention for doas/sudo) */
}

char *privilege_sudoers_text(const LinguaProfile *p)
{
    if (p->esc_tool != ESC_SUDO || !p->user_privileged)
        return NULL;
    /* %group so the snippet works even if the username changes later */
    const char *grp = privilege_group(p->distro);
    if (p->esc_passwordless)
        return xasprintf("# Installed by Lingua (phase 4)\n"
                         "%%%s ALL=(ALL:ALL) NOPASSWD: ALL\n", grp);
    return xasprintf("# Installed by Lingua (phase 4)\n"
                     "%%%s ALL=(ALL:ALL) ALL\n", grp);
}

char *privilege_doas_text(const LinguaProfile *p)
{
    if (p->esc_tool != ESC_DOAS || !p->user_privileged)
        return NULL;
    const char *grp = privilege_group(p->distro);
    if (p->esc_passwordless)
        return xasprintf("# Installed by Lingua (phase 4)\n"
                         "permit nopass :%s\n", grp);
    return xasprintf("# Installed by Lingua (phase 4)\n"
                     "permit :%s\n", grp);
}

bool privilege_apply_chroot(const LinguaProfile *p, char **err)
{
    if (str_ieq(p->distro, "nixos")) {
        LOG_DBG("privilege: NixOS renders options into configuration.nix");
        return true;    /* handled by privilege_nix_text */
    }
    if (p->esc_tool == ESC_NONE)
        return true;    /* explicit no-tool choice: nothing to do */

    /* 1. install the package */
    const char *pkg = privilege_package(p->distro, p->esc_tool);
    if (pkg) {
        LOG_STEP("Installing %s (%s)", pkg, esc_tool_str(p->esc_tool));
        Argv a;
        argv_init(&a, "sh", "-c", NULL);
        char *cmd;
        if (str_ieq(p->distro, "arch")) {
            cmd = xasprintf("pacman --noconfirm -S --needed %s", pkg);
        } else if (str_ieq(p->distro, "void")) {
            cmd = xasprintf("xbps-install -y %s", pkg);
        } else if (str_ieq(p->distro, "fedora")) {
            cmd = xasprintf("dnf install -y %s", pkg);
        } else {
            cmd = xasprintf("apt-get -y install %s", pkg);
        }
        /* NOTE: `pkg` and distro come from our own catalog/profile, and the
         * command is built from fixed strings — no client-controlled text
         * reaches the shell (same pattern as the engine repo commands). */
        argv_add(&a, cmd);
        free(cmd);
        int rc = chroot_run(LINGUA_TARGET, a.v, NULL);
        argv_free(&a);
        if (rc != 0) {
            *err = xasprintf("%s package install failed (exit %d)", pkg, rc);
            return false;
        }
    }

    /* 2. group membership */
    if (p->user_privileged) {
        const char *grp = privilege_group(p->distro);
        LOG_STEP("Adding %s to the %s group", p->username, grp);
        Argv a;
        argv_init(&a, "usermod", "-aG", grp, p->username, NULL);
        int rc = chroot_run(LINGUA_TARGET, a.v, NULL);
        argv_free(&a);
        if (rc != 0) {
            *err = xasprintf("usermod -aG %s %s failed", grp, p->username);
            return false;
        }
    }

    /* 3. write + validate the config; refuse to leave anything unvalidated */
    if (p->esc_tool == ESC_SUDO) {
        char *text = privilege_sudoers_text(p);
        if (text) {
            char *dir = xasprintf("%s/etc/sudoers.d", LINGUA_TARGET);
            mkdir_p(dir);
            free(dir);
            char *path = xasprintf("%s/etc/sudoers.d/lingua", LINGUA_TARGET);
            if (write_file_atomic(path, text, strlen(text)) != 0) {
                free(text); free(path);
                *err = xasprintf("cannot write /etc/sudoers.d/lingua");
                return false;
            }
            chmod(path, 0440);
            /* validate INSIDE the chroot so the right visudo/sudoers
             * pairing is checked; fall back to the host visudo if the
             * chroot lacks one (e.g. minimal target) */
            Argv a;
            argv_init(&a, "visudo", "-c", "-f", "/etc/sudoers.d/lingua", NULL);
            char *out = NULL;
            int rc = chroot_run(LINGUA_TARGET, a.v, &out);
            argv_free(&a);
            if (rc != 0) {
                /* fallback: host-side check of the file we just wrote */
                Argv b;
                argv_init(&b, "visudo", "-c", "-f", path, NULL);
                char *out2 = NULL;
                int rc2 = run_argv(b.v, &out2);
                argv_free(&b);
                free(out2);
                if (rc2 != 0) {
                    unlink(path);
                    free(text); free(path); free(out);
                    *err = xasprintf("sudoers snippet FAILED visudo -c: %s",
                                      out ? out : "syntax error");
                    return false;
                }
            }
            LOG_STEP("sudoers.d/lingua written (0440) and validated");
            free(out);
            free(text);
            free(path);
        }
    } else if (p->esc_tool == ESC_DOAS) {
        char *text = privilege_doas_text(p);
        if (text) {
            char *path = xasprintf("%s/etc/doas.conf", LINGUA_TARGET);
            if (write_file_atomic(path, text, strlen(text)) != 0) {
                free(text); free(path);
                *err = xasprintf("cannot write /etc/doas.conf");
                return false;
            }
            chmod(path, 0400);
            /* doas -C validates the config; opendoas only inside chroot */
            Argv a;
            argv_init(&a, "doas", "-C", "/etc/doas.conf", NULL);
            char *out = NULL;
            int rc = chroot_run(LINGUA_TARGET, a.v, &out);
            argv_free(&a);
            if (rc != 0) {
                unlink(path);
                free(text); free(path); free(out);
                *err = xasprintf("doas.conf FAILED doas -C validation: %s",
                                  out ? out : "syntax error");
                return false;
            }
            LOG_STEP("doas.conf written (0400) and validated");
            free(out);
            free(text);
            free(path);
        }
    }
    return true;
}

char *privilege_nix_text(const LinguaProfile *p)
{
    if (!str_ieq(p->distro, "nixos") || p->esc_tool == ESC_NONE)
        return xstrdup("");

    char *out = xstrdup("");
    char *old;
    if (p->esc_tool == ESC_SUDO) {
        old = out;
        out = xasprintf("%s  security.sudo.enable = true;\n", old);
        free(old);
        if (p->esc_passwordless && p->user_privileged) {
            old = out;
            out = xasprintf("%s  security.sudo.wheelNeedsPassword = false;\n", old);
            free(old);
        }
    } else {
        old = out;
        out = xasprintf("%s  security.doas.enable = true;\n", old);
        free(old);
        if (p->esc_passwordless && p->user_privileged) {
            old = out;
            out = xasprintf("%s  security.doas.wheelNeedsPassword = false;\n", old);
            free(old);
        }
    }
    if (p->user_privileged) {
        old = out;
        out = xasprintf("%s  users.users.%s.extraGroups = [ \"wheel\" ];\n",
                        old, p->username);
        free(old);
    }
    return out;
}
