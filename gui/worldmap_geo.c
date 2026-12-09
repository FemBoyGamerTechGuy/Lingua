/*
 * worldmap_geo.c — pure-data map math (see worldmap_geo.h).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "worldmap_geo.h"
#include "worldmap_data.h"

void wmap_geo_project(const WmView *v, float lon, float lat, int *x, int *y)
{
    float fx = (lon - v->lon0) / (v->lon1 - v->lon0);
    float fy = (v->lat0 - lat) / (v->lat0 - v->lat1);
    *x = v->x + (int)(fx * v->w);
    *y = v->y + (int)(fy * v->h);
}

void wmap_geo_unproject(const WmView *v, int x, int y, float *lon, float *lat)
{
    float fx = (float)(x - v->x) / (float)v->w;
    float fy = (float)(y - v->y) / (float)v->h;
    *lon = v->lon0 + fx * (v->lon1 - v->lon0);
    *lat = v->lat0 - fy * (v->lat0 - v->lat1);
}

/* ray-casting point-in-polygon on one ring of the dataset */
static bool point_in_ring(int ring_idx, float lon, float lat)
{
    int start = wm_ring_start[ring_idx];
    int n = wm_ring_len[ring_idx];
    bool inside = false;
    int j = n - 1;
    for (int i = 0; i < n; i++) {
        float ax = wm_coords[(start + i) * 2]     / 100.0f;
        float ay = wm_coords[(start + i) * 2 + 1] / 100.0f;
        float bx = wm_coords[(start + j) * 2]     / 100.0f;
        float by = wm_coords[(start + j) * 2 + 1] / 100.0f;
        if ((ay > lat) != (by > lat)) {
            float t = (lon - ax) * (by - ay) / (bx - ax) + ay;
            if (lat < t) inside = !inside;
        }
        j = i;
    }
    return inside;
}

bool wmap_point_in_country(int country_idx, float lon, float lat)
{
    if (country_idx < 0 || country_idx >= wm_n_countries) return false;
    const WmCountry *c = &wm_countries[country_idx];
    if (lon * 100 < c->bbox[0] || lon * 100 > c->bbox[2] ||
        lat * 100 < c->bbox[1] || lat * 100 > c->bbox[3])
        return false;
    for (int r = 0; r < c->ring_count; r++) {
        if (point_in_ring(c->first_ring + r, lon, lat))
            return true;      /* outer rings only in the dataset */
    }
    return false;
}

int wmap_geo_country_at(float lon, float lat)
{
    for (int i = 0; i < wm_n_countries; i++) {
        if (wmap_point_in_country(i, lon, lat))
            return i;
    }
    return -1;
}
