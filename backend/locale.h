/*
 * locale.h — timezone selection via country (map pick), locale + accounts.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The GUI shows a world map; the user selects the country they live in and
 * the installer resolves country code -> timezone(s) using the same data
 * the tz database ships (zone1970.tab), with iso3166.tab for names.
 */
#ifndef LINGUA_LOCALE_H
#define LINGUA_LOCALE_H

#include "profile.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char code[8];         /* "FR" */
    char name[64];       /* "France" */
} Country;

typedef struct {
    Country countries[LINGUA_MAX_COUNTRIES];
    size_t n;
} CountryList;

/* Load ISO 3166 country list (iso3166.tab shipped with the ISO). */
bool countries_load(CountryList *out, const char *iso3166_path);

/* Timezones for a country code (zone1970.tab, first column is CC list). */
typedef struct {
    char zones[16][64];
    size_t n;
} ZoneSet;
bool zones_for_country(const char *country_code, ZoneSet *out, const char *zone1970_path);

/* Default (most populous) zone for a country — what a one-click map pick uses. */
const char *zone_default_for_country(const char *country_code, const char *zone1970_path);

/* Verify a zone exists under /usr/share/zoneinfo (or the profile value). */
bool zone_is_valid(const char *zone);

/* Fallback data path: bundled on the ISO at /usr/share/lingua/ */
#define LINGUA_ISO3166_PATH "/usr/share/lingua/iso3166.tab"
#define LINGUA_ZONE1970_PATH "/usr/share/lingua/zone1970.tab"

/* ------------------------------------------------------------- accounts */

/* Create the user account inside the mounted target (engine-specific bits
 * like groups come from the engine; this does the common part). */
bool account_setup_chroot(const LinguaProfile *p, const char *target, char **err);

/* Hash a password with SHA-512 crypt (libxcrypt). Caller frees. */
char *password_hash(const char *password);

/* Locale sanity: does the distro support generating it?  phase 1 checks
 * against the common set compiled into the ISO. */
bool locale_is_supported(const char *locale);

#endif
