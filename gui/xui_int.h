/*
 * xui_int.h — internals shared between xui.c and the world map widget.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_XUI_INT_H
#define LINGUA_XUI_INT_H

#include "xui.h"

/* raw Xlib access for the map (polygon fills, line strips) */
Display *xui_display(void);
Drawable xui_drawable(void);
GC       xui_gc(void);
XftDraw *xui_xft_draw(void);

/* draw a filled (optionally outlined) polygon in UI colors */
void xui_x11_poly(const short *xy, int npts, XuiColor fill, XuiColor line);

/* the scripted test hook installed by the wizard for smoke testing */
extern void (*g_test_hook)(void);

#endif
