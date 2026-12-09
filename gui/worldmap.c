/*
 * worldmap.c — country-pick map: render + hit-test + zoom.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "worldmap.h"
#include "worldmap_geo.h"
#include "worldmap_data.h"
#include "xui_int.h"
#include "../common/util.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* dataset coverage (Antarctica trimmed) */
#define WM_LAT_TOP   85.0f
#define WM_LAT_BOT  (-60.0f)
#define WM_LON_LEFT (-180.0f)
#define WM_LON_RIGHT 180.0f

struct WorldMap {
    XuiWidget *w;              /* owning custom widget */
    WmView     view;                   /* current view (shares geo math) */
    int        hover;           /* country index or -1 */
    int        selected;        /* country index or -1 */
    void     (*on_select)(const char *cc, const char *name, void *user);
    void      *user;
    int        mouse_x, mouse_y; /* last known pointer (widget space) */
};

/* ------------------------------------------------------------- projection */

void wmap_project(const WorldMap *m, float lon, float lat, int *x, int *y)
{
    WmView v = m->view;                    /* geometry from the widget */
    v.x = m->w->r.x; v.y = m->w->r.y;
    v.w = m->w->r.w; v.h = m->w->r.h;
    wmap_geo_project(&v, lon, lat, x, y);
}

void wmap_unproject(const WorldMap *m, int x, int y, float *lon, float *lat)
{
    WmView v = m->view;
    v.x = m->w->r.x; v.y = m->w->r.y;
    v.w = m->w->r.w; v.h = m->w->r.h;
    wmap_geo_unproject(&v, x, y, lon, lat);
}

int wmap_country_at(const WorldMap *m, float lon, float lat)
{
    (void)m;
    return wmap_geo_country_at(lon, lat);
}

/* ------------------------------------------------------------- rendering */

static void draw_map(XuiWidget *w)
{
    WorldMap *m = w->map;
    XuiRect sea = w->r;
    xui_fill_rect(&sea, UI_MAP_SEA);

    /* draw every country whose bbox intersects the view */
    short *poly = NULL;
    size_t poly_cap = 0;
    for (int ci = 0; ci < wm_n_countries; ci++) {
        const WmCountry *c = &wm_countries[ci];
        /* bbox vs view (deg*100) */
        if (c->bbox[2] < (int)(m->view.lon0 * 100) ||
            c->bbox[0] > (int)(m->view.lon1 * 100) ||
            c->bbox[3] < (int)(m->view.lat1 * 100) ||
            c->bbox[1] > (int)(m->view.lat0 * 100))
            continue;

        XuiColor fill = UI_MAP_LAND, line = UI_MAP_SEA;
        if (ci == m->selected)      { fill = UI_MAP_SEL;   line = UI_FG; }
        else if (ci == m->hover)    { fill = UI_MAP_HOVER; }

        for (int r = 0; r < c->ring_count; r++) {
            int start = wm_ring_start[c->first_ring + r];
            int n = wm_ring_len[c->first_ring + r];
            if ((size_t)n * 2 > poly_cap) {
                poly_cap = (size_t)n * 2 * 2;
                poly = xrealloc(poly, poly_cap * sizeof(short));
            }
            /* cull + project; skip degenerate screenspace polys */
            int k = 0;
            int px = -10000, py = -10000;
            for (int i = 0; i < n; i++) {
                float lon = wm_coords[(start + i) * 2] / 100.0f;
                float lat = wm_coords[(start + i) * 2 + 1] / 100.0f;
                int x, y;
                wmap_project(m, lon, lat, &x, &y);
                if (i > 0 && abs(x - px) < 1 && abs(y - py) < 1) continue;
                poly[k * 2] = (short)x;
                poly[k * 2 + 1] = (short)y;
                px = x; py = y;
                k++;
            }
            if (k >= 3)
                xui_x11_poly(poly, k, fill, line);
        }
    }
    free(poly);

    /* graticule hint: equator + prime meridian */
    XSetForeground(xui_display(), xui_gc(), 0x1a2432);
    {
        int x, y;
        wmap_project(m, 0, 0, &x, &y);
        XDrawLine(xui_display(), xui_drawable(), xui_gc(),
                  w->r.x, y, w->r.x + w->r.w, y);
        XDrawLine(xui_display(), xui_drawable(), xui_gc(),
                  x, w->r.y, x, w->r.y + w->r.h);
    }

    /* frame */
    xui_draw_rect(&w->r, UI_BORDER);

    /* hover/selected caption */
    if (m->hover >= 0)
        xui_draw_text(w->r.x + 8, w->r.y + 18, wm_countries[m->hover].name,
                      UI_FG, "b:");
    else if (m->selected >= 0)
        xui_draw_text(w->r.x + 8, w->r.y + 18, wm_countries[m->selected].name,
                      UI_FG, "b:");
}

/* ------------------------------------------------------------- events */

static void map_click(XuiWidget *w, void *user)
{
    (void)user;
    WorldMap *m = w->map;
    float lon, lat;
    wmap_unproject(m, w->click_x, w->click_y, &lon, &lat);
    int ci = wmap_country_at(m, lon, lat);
    if (ci < 0) return;      /* ocean: ignore */
    m->selected = ci;

    /* zoom to the country bbox with margin, clamped to the world */
    const WmCountry *c = &wm_countries[ci];
    float margin_lon = (c->bbox[2] - c->bbox[0]) / 100.0f * 0.8f + 1.0f;
    float margin_lat = (c->bbox[3] - c->bbox[1]) / 100.0f * 0.8f + 1.0f;
    m->view.lon0 = c->bbox[0] / 100.0f - margin_lon;
    m->view.lon1 = c->bbox[2] / 100.0f + margin_lon;
    m->view.lat0 = c->bbox[3] / 100.0f + margin_lat;
    m->view.lat1 = c->bbox[1] / 100.0f - margin_lat;
    if (m->view.lon0 < WM_LON_LEFT) m->view.lon0 = WM_LON_LEFT;
    if (m->view.lon1 > WM_LON_RIGHT) m->view.lon1 = WM_LON_RIGHT;
    if (m->view.lat0 > WM_LAT_TOP) m->view.lat0 = WM_LAT_TOP;
    if (m->view.lat1 < WM_LAT_BOT) m->view.lat1 = WM_LAT_BOT;
    /* keep the aspect sane: fit the lon span to the widget's aspect */
    float span_lon = m->view.lon1 - m->view.lon0;
    float span_lat = m->view.lat0 - m->view.lat1;
    float target_lat_span = span_lon * (float)w->r.h / (float)w->r.w;
    if (target_lat_span > span_lat) {
        float add = (target_lat_span - span_lat) / 2;
        m->view.lat0 += add;
        m->view.lat1 -= add;
        if (m->view.lat0 > WM_LAT_TOP) { float d = m->view.lat0 - WM_LAT_TOP; m->view.lat0 = WM_LAT_TOP; m->view.lat1 -= d; }
        if (m->view.lat1 < WM_LAT_BOT) { float d = WM_LAT_BOT - m->view.lat1; m->view.lat1 = WM_LAT_BOT; m->view.lat0 += d; }
    }

    if (m->on_select)
        m->on_select(c->cc, c->name, m->user);
    xui_redraw();
}

/* xui routes MotionNotify; the map needs the pointer for hover + zoom-on-
 * scroll.  We piggyback on the custom widget's draw: hover updates happen
 * through the global hook below (installed by wmap_create). */
static WorldMap *g_active_map;

static void map_motion_hook(int x, int y)
{
    WorldMap *m = g_active_map;
    if (!m) return;
    /* x,y arrive in WINDOW coordinates; convert to widget space */
    int wx = x - m->w->r.x;
    int wy = y - m->w->r.y;
    m->mouse_x = wx;
    m->mouse_y = wy;
    if (!xui_pt_in_rect(&m->w->r, x, y)) { 
        if (m->hover != -1) { m->hover = -1; xui_redraw(); }
        return;
    }
    float lon, lat;
    wmap_unproject(m, x, y, &lon, &lat);
    int ci = wmap_country_at(m, lon, lat);
    if (ci != m->hover) {
        m->hover = ci;
        xui_redraw();
    }
}

/* ------------------------------------------------------------- public API */

WorldMap *wmap_create(XuiWidget *slot, const char *selected_cc)
{
    WorldMap *m = xmalloc(sizeof *m);
    memset(m, 0, sizeof *m);
    m->w = slot;
    m->hover = -1;
    m->selected = -1;
    wmap_reset_view(m);
    if (selected_cc && *selected_cc)
        wmap_set_selected(m, selected_cc);
    slot->map = m;
    slot->draw = draw_map;
    slot->on_click = map_click;
    g_active_map = m;
    return m;
}

void wmap_on_select(WorldMap *m, void (*cb)(const char *cc, const char *name, void *user), void *user)
{
    m->on_select = cb;
    m->user = user;
}

void wmap_set_selected(WorldMap *m, const char *cc)
{
    for (int i = 0; i < wm_n_countries; i++) {
        if (strcmp(wm_countries[i].cc, cc) == 0) {
            m->selected = i;
            return;
        }
    }
    m->selected = -1;
}

void wmap_reset_view(WorldMap *m)
{
    m->view.lon0 = WM_LON_LEFT;
    m->view.lon1 = WM_LON_RIGHT;
    m->view.lat0 = WM_LAT_TOP;
    m->view.lat1 = WM_LAT_BOT;
    xui_redraw();
}

/* pointer-position bridge used by the wizard's motion handler */
void wmap_notify_pointer(int win_x, int win_y)
{
    map_motion_hook(win_x, win_y);
}
