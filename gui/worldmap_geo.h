/*
 * worldmap_geo.h — pure-data map math: projection + hit-testing.
 * No X11 — unit-testable everywhere.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_WORLDMAP_GEO_H
#define LINGUA_WORLDMAP_GEO_H

#include <stdbool.h>

typedef struct { float lon0, lat0, lon1, lat1; int x, y, w, h; } WmView;

/* project lon/lat (degrees) into view pixel space */
void wmap_geo_project(const WmView *v, float lon, float lat, int *x, int *y);
/* inverse */
void wmap_geo_unproject(const WmView *v, int x, int y, float *lon, float *lat);
/* ray-cast point-in-country on the dataset */
bool wmap_point_in_country(int country_idx, float lon, float lat);
/* first country containing the point or -1 */
int  wmap_geo_country_at(float lon, float lat);

#endif
