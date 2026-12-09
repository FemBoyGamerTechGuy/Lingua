/*
 * mirrors.h — per-distro mirror candidates + speed test + cache.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Phase 3: the user can pick a mirror instead of the default; the GUI shows
 * a ranked list (curl HEAD latency probe), and a small cache under /run
 * keeps the last ranking so offline seconds run from the same choice.
 */
#ifndef LINGUA_MIRRORS_H
#define LINGUA_MIRRORS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char     url[256];
    char     label[64];
    double   latency_ms;     /* -1 = unreachable */
    bool     from_cache;
} MirrorProbe;

typedef struct {
    MirrorProbe items[12];
    size_t      n;
} MirrorRanking;

/* Candidate mirrors for a distro (always includes the default first). */
const char *const *mirrors_candidates(const char *distro, size_t *n);

/* Probe all candidates for a distro; returns a ranking sorted best-first.
 * Writes /run/lingua-mirror-cache.json so the result survives reconnects
 * (and is honest about being stale via from_cache). */
bool mirrors_speed_test(const char *distro, const char *arch,
                       MirrorRanking *out, char **err);

/* Load the cached ranking for a distro (false when no fresh cache). */
bool mirrors_cache_load(const char *distro, MirrorRanking *out);

/* Resolve the effective mirror URL for a profile: the profile's explicit
 * choice, else the cached winner, else the distro default. */
char *mirrors_effective(const char *distro, const char *profile_mirror,
                        const char *arch);

#endif
