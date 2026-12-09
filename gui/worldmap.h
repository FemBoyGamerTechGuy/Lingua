/*
 * worldmap.h — the Calamares-style country pick map (render + hit-test).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Projection: plain equirectangular (lon/lat -> x/y linear).  Perfect for
 * an installer: zero distortion of *shape* expectations, trivially exact
 * hit-testing, no dependencies.  The map covers lon [-180,180],
 * lat [85,-60] (Antarctica trimmed — it has no timezone choices to make).
 *
 * Interactions:
 *  - hover: highlight the country under the pointer (bbox + ray cast)
 *  - click: select the country; the map zooms to its bbox with a smooth
 *    factor; selection reported through the on_select callback with the
 *    ISO-3166 alpha-2 code (the code the rest of Lingua uses)
 *  - scroll wheel: zoom in/out around the pointer
 *  - the "reset view" button in the page reverts to the whole world
 */
#ifndef LINGUA_WORLDMAP_H
#define LINGUA_WORLDMAP_H

#include "xui.h"

#include <stdbool.h>

typedef struct WorldMap WorldMap;

/* Create the map widget at (x,y,w,h).  selected_cc = current alpha-2 code. */
WorldMap *wmap_create(XuiWidget *slot, const char *selected_cc);

/* Set callback: user picks a country (alpha-2 code + English name). */
void wmap_on_select(WorldMap *m, void (*cb)(const char *cc, const char *name, void *user), void *user);

/* Update the selection (e.g. from a loaded profile). */
void wmap_set_selected(WorldMap *m, const char *cc);

/* Reset to whole-world view. */
void wmap_reset_view(WorldMap *m);

/* Internals used by the widget glue + tests (no X11 needed for these): */
/* project lon/lat (degrees) to widget pixels given view rect */
void wmap_project(const WorldMap *m, float lon, float lat, int *x, int *y);
/* inverse: widget pixels -> lon/lat */
void wmap_unproject(const WorldMap *m, int x, int y, float *lon, float *lat);
/* which country contains this lon/lat?  NULL / -1 when ocean */
int  wmap_country_at(const WorldMap *m, float lon, float lat);
/* point in polygon on the raw dataset (unit-testable without a map) */
bool wmap_point_in_country(int country_idx, float lon, float lat);

#endif
