/*
 * engine.c — engine registry: distro id -> engine.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "engines.h"
#include "../../common/lingua.h"
#include "../../common/util.h"
#include <unistd.h>

static Engine engines[] = {
    {
        .id = "debootstrap", .distro = "debian", .binary = "debootstrap",
        .bundled_on_iso = true,
        .install = engine_debootstrap_install,
    },
    {
        .id = "debootstrap", .distro = "ubuntu", .binary = "debootstrap",
        .bundled_on_iso = true,
        .install = engine_debootstrap_install,
    },
    {
        .id = "pacstrap", .distro = "arch", .binary = "pacstrap",
        .bundled_on_iso = true,
        .install = engine_pacstrap_install,
    },
    {
        .id = "dnf", .distro = "fedora", .binary = "dnf",
        .bundled_on_iso = true,
        .install = engine_dnf_install,
    },
    {
        .id = "xbps", .distro = "void", .binary = "xbps-install",
        .bundled_on_iso = true,
        .install = engine_xbps_install,
    },
    {
        .id = "nix", .distro = "nixos", .binary = "nixos-install",
        .bundled_on_iso = true,
        .install = engine_nix_install,
    },
};

const Engine *engine_for(const char *distro)
{
    for (size_t i = 0; i < sizeof engines / sizeof engines[0]; i++)
        if (str_ieq(engines[i].distro, distro))
            return &engines[i];
    return NULL;
}
