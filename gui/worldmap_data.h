/*
 * worldmap_data.h — generated alongside worldmap_data.c.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_WORLDMAP_DATA_H
#define LINGUA_WORLDMAP_DATA_H

#include <stdint.h>

typedef struct {
    const char *a3;        /* ISO 3166-1 alpha-3, "FRA" */
    const char *name;      /* English display name */
    const char *cc;        /* ISO 3166-1 alpha-2, "FR" (Lingua code) */
    uint16_t    first_ring;
    uint16_t    ring_count;
    int16_t     bbox[4];   /* lonMin, latMin, lonMax, latMax (deg*100) */
} WmCountry;

#define WM_MAX_COUNTRIES 178

extern const int16_t   wm_coords[];
extern const uint16_t  wm_ring_start[];
extern const uint16_t  wm_ring_len[];
extern const WmCountry wm_countries[];
extern const int wm_n_countries;
extern const int wm_n_rings;
extern const int wm_n_coords;

#endif
