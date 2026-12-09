/*
 * locale.c — country/timezone data + account helpers.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "locale.h"
#include "lingua.h"
#include "log.h"
#include "proc.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------ countries */

bool countries_load(CountryList *out, const char *iso3166_path)
{
    memset(out, 0, sizeof *out);
    size_t len = 0;
    char *data = read_file_all(iso3166_path, &len);
    if (!data) return false;

    char *save = NULL;
    char *line = strtok_r(data, "\n", &save);
    while (line && out->n < LINGUA_MAX_COUNTRIES) {
        if (line[0] == '#' || strlen(line) < 3) { line = strtok_r(NULL, "\n", &save); continue; }
        /* format: "CC<TAB>Country Name" */
        if (isupper((unsigned char)line[0]) && isupper((unsigned char)line[1])) {
            Country *c = &out->countries[out->n++];
            snprintf(c->code, sizeof c->code, "%.2s", line);
            const char *name = line + 2;
            while (*name == '\t' || *name == ' ') name++;
            snprintf(c->name, sizeof c->name, "%s", name);
            str_trim(c->name);
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(data);
    return out->n > 0;
}

/* zone1970.tab format: "CC1,CC2<TAB>coordinates<TAB>Region/City"
 * (some rows list several country codes) */
bool zones_for_country(const char *country_code, ZoneSet *out, const char *zone1970_path)
{
    memset(out, 0, sizeof *out);
    size_t len = 0;
    char *data = read_file_all(zone1970_path, &len);
    if (!data) return false;

    char *save = NULL;
    char *line = strtok_r(data, "\n", &save);
    while (line) {
        if (line[0] != '#') {
            /* check the country code list before the first tab */
            char *tab = strchr(line, '\t');
            if (tab) {
                char ccs[64];
                size_t cclen = (size_t)(tab - line);
                if (cclen < sizeof ccs) {
                    memcpy(ccs, line, cclen);
                    ccs[cclen] = '\0';
                    /* CC entries are comma separated */
                    char *ccsave = NULL;
                    char *cc = strtok_r(ccs, ",", &ccsave);
                    while (cc) {
                        if (str_ieq(cc, country_code)) {
                            /* zone name after the second tab */
                            char *z = strchr(tab + 1, '\t');
                            if (z && out->n < 16) {
                                z++;
                                snprintf(out->zones[out->n], 64, "%s", str_trim(z));
                                out->n++;
                            }
                        }
                        cc = strtok_r(NULL, ",", &ccsave);
                    }
                }
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(data);
    return out->n > 0;
}

const char *zone_default_for_country(const char *country_code, const char *zone1970_path)
{
    static char buf[64];
    ZoneSet z;
    if (!zones_for_country(country_code, &z, zone1970_path)) return "UTC";
    /* first row in zone1970.tab is the most representative zone */
    snprintf(buf, sizeof buf, "%s", z.zones[0]);
    return buf;
}

bool zone_is_valid(const char *zone)
{
    if (!zone || !*zone || strchr(zone, ';') || strchr(zone, ' ')) return false;
    char path[LINGUA_MAX_PATH];
    snprintf(path, sizeof path, "/usr/share/zoneinfo/%s", zone);
    if (path_exists(path)) return true;
    snprintf(path, sizeof path, LINGUA_ZONE1970_PATH "/../zoneinfo/%s", zone);
    return path_exists(path);
}

/* ------------------------------------------------------------ passwords */

char *password_hash(const char *password)
{
    /* SHA-512 crypt with per-install random salt */
    static const char saltchars[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./";
    char salt[32];
    srand((unsigned)(getpid() ^ (unsigned)time(NULL)));
    snprintf(salt, sizeof salt, "$6$");
    for (int i = 4; i < 20; i++)
        salt[i] = saltchars[rand() % (sizeof saltchars - 1)];
    salt[20] = '\0';

    char *hash = crypt(password, salt);
    return hash ? xstrdup(hash) : NULL;
}

bool locale_is_supported(const char *locale)
{
    /* the ISO ships locale-archive with the most common locales; anything
     * else degrades to en_US.UTF-8 with a warning */
    static const char *common[] = {
        "en_US.UTF-8", "en_GB.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8",
        "es_ES.UTF-8", "it_IT.UTF-8", "pt_BR.UTF-8", "pt_PT.UTF-8",
        "nl_NL.UTF-8", "ru_RU.UTF-8", "pl_PL.UTF-8", "tr_TR.UTF-8",
        "sv_SE.UTF-8", "ja_JP.UTF-8", "ko_KR.UTF-8", "zh_CN.UTF-8",
        "zh_TW.UTF-8", "cs_CZ.UTF-8", "el_GR.UTF-8", "he_IL.UTF-8",
        "ar_EG.UTF-8", "da_DK.UTF-8", "fi_FI.UTF-8", "nb_NO.UTF-8",
        "hu_HU.UTF-8", "ro_RO.UTF-8", "uk_UA.UTF-8", "ca_ES.UTF-8",
        "th_TH.UTF-8", "vi_VN.UTF-8", "id_ID.UTF-8", "hi_IN.UTF-8",
        NULL
    };
    if (!locale) return false;
    for (size_t i = 0; common[i]; i++)
        if (strcmp(common[i], locale) == 0) return true;
    return false;
}

/* ------------------------------------------------------------ accounts */

bool account_setup_chroot(const LinguaProfile *p, const char *target, char **err)
{
    /* user with sudo (or wheel, engine adds the group) + hashed password */
    LOG_STEP("Creating user %s", p->username);

    /* passwd: engine writes it (different layout per distro family);
     * here we just verify the account hash exists */
    if (!p->password_hash[0]) {
        *err = xasprintf("no password hash for %s", p->username);
        return false;
    }

    Argv a;
    argv_init(&a, "useradd", "-m", "-s", "/bin/bash", NULL);
    if (p->fullname[0]) argv_add(&a, "-c");
    if (p->fullname[0]) argv_add(&a, p->fullname);
    argv_addf(&a, "-p");
    argv_add(&a, p->password_hash);
    argv_add(&a, p->username);
    /* run inside the chroot */
    int rc = chroot_run(target, a.v, NULL);
    argv_free(&a);
    if (rc != 0) {
        *err = xasprintf("useradd failed for %s (exit %d)", p->username, rc);
        return false;
    }

    /* group membership: common admin groups, distro wheels handled by engine */
    static const char *groups[] = { "wheel", "sudo", "adm", "video", "audio", NULL };
    for (size_t i = 0; groups[i]; i++) {
        Argv g;
        argv_init(&g, "usermod", "-aG", groups[i], p->username, NULL);
        chroot_run(target, g.v, NULL);   /* group may not exist on every distro */
        argv_free(&g);
    }
    return true;
}
