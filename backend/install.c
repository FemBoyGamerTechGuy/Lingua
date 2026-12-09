/*
 * install.c — install orchestrator: plan, execute, dry-run.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "install.h"
#include "bootloader.h"
#include "catalog.h"
#include "engines/engines.h"
#include "lingua.h"
#include "log.h"
#include "proc.h"
#include "sysinfo.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool install_distro_supported(const char *distro)
{
    return catalog_distro(distro) != NULL;
}

/* preflight: everything checked BEFORE any disk modification */
static bool preflight(const LinguaProfile *p, DiskList *disks, const Disk **target_out,
                     char **err)
{
    /* 0. VM-only guard */
    char *why = NULL;
    if (!vm_guard_allow(&why)) {
        *err = xasprintf("refused: %s", why);
        free(why);
        return false;
    }
    free(why);

    /* 1. network: installs ALWAYS come from the network */
    if (!sys_has_internet()) {
        *err = xasprintf("no internet connection — Lingua installs strictly "
                        "from network mirrors (never from local packages)");
        return false;
    }

    /* 2. target disk */
    disks_scan(disks);
    const Disk *d = disks_find(disks, p->target_disk);
    if (!d) {
        *err = xasprintf("target disk %s not found", p->target_disk);
        return false;
    }
    if (d->is_installer_medium) {
        *err = xasprintf("%s is the installer medium — refusing to wipe it", d->path);
        return false;
    }
    const DistroInfo *di = catalog_distro(p->distro);
    if (di && !disks_greater_than_min(d, di->min_disk_mib)) {
        char *h = size_human(d->size_bytes);
        *err = xasprintf("%s (%s) is smaller than the %llu MiB minimum for %s",
                         d->path, h, (unsigned long long)di->min_disk_mib, di->name);
        free(h);
        return false;
    }

    /* 3. firmware vs bootloader policy */
    char *verr = profile_validate(p, sys_is_uefi());
    if (verr) {
        *err = verr;
        return false;
    }

    *target_out = d;
    return true;
}

bool install_dry_run(const LinguaProfile *p, char **err)
{
    DiskList disks;
    const Disk *target = NULL;
    if (!preflight(p, &disks, &target, err)) return false;

    const DistroInfo *di = catalog_distro(p->distro);
    const Engine *eng = engine_for(p->distro);

    printf("Lingua %s — DRY RUN (no changes will be made)\n", LINGUA_VERSION);
    printf("=============================================================\n");
    printf("Distro:        %s (%s)\n", di->name, di->family);
    printf("Release:       %s\n", p->release);
    printf("Engine:        %s (%s)\n", eng->id, eng->binary);
    printf("Firmware:      %s\n", sys_is_uefi() ? "UEFI" : "BIOS (MBR)");
    printf("Target disk:   %s — %s, %s\n", target->path, target->model,
           size_human(target->size_bytes));
    printf("Kernel:        %s\n", p->kernel);
    printf("Timezone:      %s (country %s)\n", p->timezone, p->country_code);
    printf("Locale:        %s\n", p->locale);
    printf("User:          %s\n", p->username);
    printf("Hostname:      %s\n", p->hostname);
    printf("Partitioning:  %s\n", part_mode_str(p->part_mode));
    printf("Bootloader:    %s%s\n", bootloader_str(p->bootloader),
           p->bootloader == BOOTLOADER_SYSTEMD_BOOT || p->bootloader == BOOTLOADER_EFISTUB
               ? " (UEFI only)" : "");
    printf("NVIDIA:        %s (modeset=%s)\n", nv_driver_str(p->nv_driver),
           p->nv_modeset ? "on (recommended)" : "off");
    printf("Desktop:       %s (%s)\n", desktop_human(p->desktop), p->display_manager);
    printf("Repos:         nonfree=%d extras=%d multilib=%d testing=%d\n",
           p->repo_nonfree, p->repo_extras, p->repo_multilib, p->repo_testing);

    printf("\n--- partition plan (sfdisk script) ---\n%s\n",
           disks_sfdisk_script(target, p));

    printf("--- packages ---\n");
    size_t nn = 0;
    const NvChoice *nv = catalog_nv_choices(p->distro, &nn);
    for (size_t i = 0; i < nn; i++) {
        if (nv[i].driver == p->nv_driver && nv[i].packages[0]) {
            printf("NVIDIA (%s):", nv[i].summary);
            for (size_t j = 0; nv[i].packages[j]; j++) printf(" %s", nv[i].packages[j]);
            printf("\n");
        }
    }
    const DeChoice *de = catalog_de_for(p->distro, p->desktop);
    if (de && de->packages[0]) {
        printf("Desktop (%s):", desktop_human(p->desktop));
        for (size_t j = 0; de->packages[j]; j++) printf(" %s", de->packages[j]);
        printf("\n");
    }
    printf("\nDry run complete — nothing was modified.\n");
    return true;
}

bool install_execute(const LinguaProfile *p, char **err)
{
    /* 0-3: checks */
    DiskList disks;
    const Disk *target = NULL;
    if (!preflight(p, &disks, &target, err)) return false;

    const Engine *eng = engine_for(p->distro);
    if (!eng) {
        *err = xasprintf("no install engine for distro '%s'", p->distro);
        return false;
    }

    char *dname = xasprintf("%s %s", p->distro, p->release);
    LOG_STEP("Starting installation of %s onto %s", dname, target->path);
    free(dname);

    /* 4: partition */
    if (p->part_mode != PART_MODE_MANUAL) {
        LOG_STEP("Planning guided partition layout");
        if (!disks_plan_guided(target, sys_is_uefi(), (LinguaProfile *)p, err))
            return false;
    }

    if (!disks_apply(target, p, err)) return false;

    /* 5: engine */
    if (!eng->install(p, target, err)) {
        LOG_ERR("engine failed: %s", *err ? *err : "unknown");
        return false;
    }

    /* fstab (engines may have added entries; regenerate is safe) */
    if (!engine_gen_fstab(p, err)) return false;

    /* 6: bootloader (NixOS does it in configuration.nix) */
    if (!str_ieq(p->distro, "nixos")) {
        if (!bootloader_install(p, target, err)) {
            LOG_ERR("bootloader failed: %s", *err ? *err : "unknown");
            return false;
        }
    }

    /* 7: sync + unmount */
    LOG_STEP("Finishing up (sync, unmount)");
    sync();
    Argv um;
    argv_init(&um, "umount", "-R", (char *)LINGUA_TARGET, NULL);
    run_argv(um.v, NULL);
    argv_free(&um);

    LOG_STEP("Installation finished — reboot into your new system");
    return true;
}
