/*
 * install.h — the top-level install orchestrator.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_INSTALL_H
#define LINGUA_INSTALL_H

#include "disks.h"
#include "profile.h"

#include <stdbool.h>

/* Execute the full install described by the profile.
 *
 * Sequence:
 *   0. VM-only guard (refuses on bare metal unless LINGUA_UNSAFE=1)
 *   1. sanity: network online, target disk exists + not the live medium
 *   2. guided/semi planning (manual uses the layout straight from the profile)
 *   3. partition + mkfs + mount + fstab
 *   4. engine bootstraps + configures (repos, NVIDIA, DE, locale, accounts)
 *   5. bootloader
 *   6. sync + unmount
 *
 * err is malloc'd on failure. Progress goes through the log sink, so both
 * the CLI (stderr) and the GUI (IPC events) get live updates. */
bool install_execute(const LinguaProfile *p, char **err);

/* Same, but stop before touching the disk: the dry-run mode prints the
 * exact plan (sfdisk script, package lists, engine commands). */
bool install_dry_run(const LinguaProfile *p, char **err);

/* utility: is a distro id supported at all? */
bool install_distro_supported(const char *distro);

#endif
