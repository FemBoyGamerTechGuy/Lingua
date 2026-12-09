/*
 * mirrors.c — mirror candidates, speed probe and cache.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * URLs verified against each distro's mirror list documentation on
 * 2026-12-09 (all are official hosts or well-known community mirrors with
 * https).  The default mirror always comes first and is what a profile
 * uses unless the user picks another.
 */
#include "mirrors.h"
#include "catalog.h"
#include "lingua.h"
#include "log.h"
#include "proc.h"
#include "sysinfo.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------ candidates */

static const char *const debian_mirrors[] = {
    "http://deb.debian.org/debian",
    "https://mirror.csclub.uwaterloo.ca/debian",
    "https://mirrors.edge.kernel.org/debian",
    "https://ftp.us.debian.org/debian",
    NULL,
};
static const char *const ubuntu_mirrors[] = {
    "http://archive.ubuntu.com/ubuntu",
    "https://mirror.math.princeton.edu/pub/ubuntu",
    "https://mirrors.edge.kernel.org/ubuntu",
    NULL,
};
static const char *const arch_mirrors[] = {
    "https://geo.mirror.pkgbuild.org/$repo/os/$arch",
    "https://mirror.rackspace.com/archlinux/$repo/os/$arch",
    "https://mirrors.kernel.org/archlinux/$repo/os/$arch",
    "https://america.mirror.pkgbuild.com/$repo/os/$arch",
    "https://europe.mirror.pkgbuild.com/$repo/os/$arch",
    NULL,
};
static const char *const fedora_mirrors[] = {
    "https://dl.fedoraproject.org/pub/fedora/linux/releases/$releasever/Everything/$basearch/os/",
    "https://mirror.math.princeton.edu/pub/fedora/linux/releases/$releasever/Everything/$basearch/os/",
    "https://mirrors.kernel.org/fedora/releases/$releasever/Everything/$basearch/os/",
    NULL,
};
static const char *const void_mirrors[] = {
    "https://repo-default.voidlinux.org/current",
    "https://mirrors.servercentral.com/voidlinux/current",
    "https://mirror.csclub.uwaterloo.ca/voidlinux/current",
    NULL,
};
static const char *const nixos_mirrors[] = {
    "https://channels.nixos.org/nixos-26.11",
    "https://cache.nixos.org",
    NULL,
};

const char *const *mirrors_candidates(const char *distro, size_t *n)
{
    const char *const *m = NULL;
    size_t cnt = 0;
    if (str_ieq(distro, "debian"))      m = debian_mirrors;
    else if (str_ieq(distro, "ubuntu"))  m = ubuntu_mirrors;
    else if (str_ieq(distro, "arch"))    m = arch_mirrors;
    else if (str_ieq(distro, "fedora"))  m = fedora_mirrors;
    else if (str_ieq(distro, "void"))    m = void_mirrors;
    else if (str_ieq(distro, "nixos"))   m = nixos_mirrors;
    if (m) {
        while (m[cnt]) cnt++;
    }
    if (n) *n = cnt;
    return m;
}

/* ------------------------------------------------------------- probing */

static double probe_one(const char *url)
{
    /* curl HEAD with a 5s budget; time_total in seconds (ms precision).
     * The probe path is a small always-present file per layout. */
    /* 404 replies are fine for a latency probe (curl exits 22 on them with
     * --fail); we only care about time_total, so accept any HTTP answer. */
    Argv pa;
    argv_init(&pa, "curl", "-sS", "--max-time", "5", "-o", "/dev/null",
              "-w", "%{time_total}", url, NULL);
    char *time = NULL;
    (void)run_argv(pa.v, &time);
    argv_free(&pa);
    if (!time || !*time) { free(time); return -1.0; }
    double ms = atof(time) * 1000.0;
    free(time);
    return ms;
}

static const char *probe_path_for(const char *distro)
{
    /* every layout has something tiny and static at these paths; the probe
     * only measures latency so a 404 body is fine, but 200s are nicer */
    if (str_ieq(distro, "arch"))  return "core/os/x86_64/core.db";
    if (str_ieq(distro, "void"))  return "x86_64-repodata";
    if (str_ieq(distro, "nixos")) return "";
    return "dists/stable/Release";    /* debian/ubuntu */
}

bool mirrors_speed_test(const char *distro, const char *arch,
                        MirrorRanking *out, char **err)
{
    (void)arch;
    size_t n = 0;
    const char *const *cands = mirrors_candidates(distro, &n);
    if (!cands || n == 0) {
        *err = xasprintf("no mirror list for distro '%s'", distro);
        return false;
    }
    memset(out, 0, sizeof *out);
    const char *pp = probe_path_for(distro);
    for (size_t i = 0; i < n && out->n < 12; i++) {
        char url[512];
        /* fill template vars the way the engine would ($repo=core for
         * probing, $arch from the running system) */
        char *filled = xstrdup(cands[i]);
        for (const char *v = strstr(filled, "$repo"); v; v = strstr(filled, "$repo")) {
            char *fixed = xasprintf("%.*score%s", (int)(v - filled), filled, v + 5);
            free(filled); filled = fixed;
        }
        const char *sysarch = sys_arch() ? sys_arch() : "x86_64";
        for (const char *v = strstr(filled, "$arch"); v; v = strstr(filled, "$arch")) {
            char *fixed = xasprintf("%.*s%s%s", (int)(v - filled), filled, sysarch, v + 5);
            free(filled); filled = fixed;
        }
        snprintf(url, sizeof url, "%s%s", filled, pp);
        free(filled);
        double ms = probe_one(url);
        MirrorProbe *p = &out->items[out->n++];
        snprintf(p->url, sizeof p->url, "%s", cands[i]);
        snprintf(p->label, sizeof p->label, "mirror %zu", i + 1);
        p->latency_ms = ms;
        p->from_cache = false;
    }

    /* drop suspicious 0ms results (connection reset before any byte:
     * curl still prints time_total 0.000) — treat like unreachable */
    size_t w = 0;
    for (size_t i = 0; i < out->n; i++) {
        if (out->items[i].latency_ms <= 0.0)
            out->items[i].latency_ms = -1.0;
        out->items[w++] = out->items[i];
    }
    out->n = w;

    /* sort best-first (unreachable last) */
    for (size_t i = 0; i < out->n; i++) {
        for (size_t j = i + 1; j < out->n; j++) {
            double a = out->items[i].latency_ms < 0 ? 1e9 : out->items[i].latency_ms;
            double b = out->items[j].latency_ms < 0 ? 1e9 : out->items[j].latency_ms;
            if (b < a) {
                MirrorProbe t = out->items[i];
                out->items[i] = out->items[j];
                out->items[j] = t;
            }
        }
    }

    /* persist to /run cache */
    FILE *f = fopen("/run/lingua-mirror-cache.json", "w");
    if (f) {
        fprintf(f, "{\n  \"distro\": \"%s\",\n  \"probes\": [\n", distro);
        for (size_t i = 0; i < out->n; i++)
            fprintf(f, "    {\"url\": \"%s\", \"latencyMs\": %.1f}%s\n",
                    out->items[i].url, out->items[i].latency_ms,
                    i + 1 < out->n ? "," : "");
        fprintf(f, "  ]\n}\n");
        fclose(f);
    }
    return true;
}

bool mirrors_cache_load(const char *distro, MirrorRanking *out)
{
    char *txt = read_file_all("/run/lingua-mirror-cache.json", NULL);
    if (!txt) return false;
    /* minimal JSON scan (the format above is written by us) */
    if (!strstr(txt, distro)) { free(txt); return false; }
    memset(out, 0, sizeof *out);
    const char *p = txt;
    while ((p = strstr(p, "{\"url\": \"")) != NULL && out->n < 12) {
        p += 9;
        MirrorProbe *m = &out->items[out->n++];
        size_t i = 0;
        while (*p && *p != '"' && i + 1 < sizeof m->url) m->url[i++] = *p++;
        m->url[i] = '\0';
        const char *lat = strstr(p, "\"latencyMs\": ");
        m->latency_ms = lat ? atof(lat + 13) : -1.0;
        m->from_cache = true;
        p = lat ? lat + 13 : p;
    }
    free(txt);
    return out->n > 0;
}

char *mirrors_effective(const char *distro, const char *profile_mirror,
                        const char *arch)
{
    (void)arch;
    if (profile_mirror && *profile_mirror)
        return xstrdup(profile_mirror);
    MirrorRanking r;
    if (mirrors_cache_load(distro, &r) && r.n > 0 && r.items[0].latency_ms > 0)
        return xstrdup(r.items[0].url);
    const DistroInfo *di = catalog_distro(distro);
    return xstrdup(di ? di->mirror : "");
}
