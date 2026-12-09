/*
 * xui.c — mini X11/Xft toolkit implementation.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xui.h"
#include "../common/util.h"

#include <X11/Xutil.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/time.h>
#include <errno.h>

/* ------------------------------------------------------------------ state */

static Display  *g_dpy;
static Window    g_win;
static int       g_scr;
static GC        g_gc;
static Pixmap    g_buf;             /* double-buffer */
static int       g_w, g_h;
static bool      g_quit;
static bool      g_dirty = true;
static XuiWidget *g_widgets;         /* list head */
static XuiApp   *g_app;
static XftDraw  *g_xft;
static XftFont  *g_font_reg, *g_font_bold, *g_font_dim, *g_font_big, *g_font_mono;
static bool      g_need_clip_reset;
void           (*g_test_hook)(void);

/* map needs raw Xlib access for polygons */
#include <X11/Xutil.h>

/* ------------------------------------------------------------------ fonts */

static XftFont *font_load(const char *spec)
{
    XftFont *f = XftFontOpenName(g_dpy, g_scr, spec);
    return f;
}

static XftFont *font_of(const char *font)
{
    if (!font) return g_font_reg;
    if (font[0] == 'b' && font[1] == ':') return g_font_bold;
    if (font[0] == 'd' && font[1] == ':') return g_font_dim;
    if (font[0] == 'g' && font[1] == ':') return g_font_big;
    if (font[0] == 'm' && font[1] == ':') return g_font_mono;
    return g_font_reg;
}

/* ------------------------------------------------------------------ core */

bool xui_init(XuiApp *app, int width, int height, const char *title)
{
    g_app = app;
    g_dpy = XOpenDisplay(NULL);
    if (!g_dpy) {
        fprintf(stderr, "gui: cannot open X display — is $DISPLAY set?\n");
        return false;
    }
    g_scr = DefaultScreen(g_dpy);

    XSetWindowAttributes attrs = {
        .event_mask = ExposureMask | StructureNotifyMask | KeyPressMask |
                      KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                      PointerMotionMask | FocusChangeMask,
    };
    g_win = XCreateWindow(g_dpy, RootWindow(g_dpy, g_scr),
                          0, 0, width, height, 0,
                          DefaultDepth(g_dpy, g_scr), InputOutput,
                          DefaultVisual(g_dpy, g_scr),
                          CWEventMask, &attrs);
    XStoreName(g_dpy, g_win, title ? title : "Lingua");
    XMapWindow(g_dpy, g_win);

    XSetBackground(g_dpy, DefaultGC(g_dpy, g_scr), 0x10141a);

    g_gc = XCreateGC(g_dpy, g_win, 0, NULL);
    g_w = width;
    g_h = height;
    g_buf = XCreatePixmap(g_dpy, g_win, g_w, g_h, DefaultDepth(g_dpy, g_scr));

    g_xft = XftDrawCreate(g_dpy, g_buf, DefaultVisual(g_dpy, g_scr),
                          DefaultColormap(g_dpy, g_scr));

    /* Fonts: DejaVu is ubiquitous on live media; fall back through the
     * fontconfig pattern until something matches. */
    static const char *specs[] = {
        "sans:size=11", "DejaVu Sans:size=11", "Noto Sans:size=11",
        "FreeSans:size=11", "fixed",
    };
    static const char *bold_specs[] = {
        "sans:bold:size=13", "DejaVu Sans:bold:size=13", "Noto Sans:bold:size=13",
        "FreeSans:bold:size=13",
    };
    g_font_reg  = font_load(specs[0]);
    if (!g_font_reg)  g_font_reg  = font_load(specs[1]);
    if (!g_font_reg)  g_font_reg  = font_load(specs[2]);
    if (!g_font_reg)  g_font_reg  = font_load(specs[3]);
    if (!g_font_reg)  g_font_reg  = font_load(specs[4]);
    g_font_bold = font_load(bold_specs[0]);
    if (!g_font_bold) g_font_bold = font_load(bold_specs[1]);
    if (!g_font_bold) g_font_bold = g_font_reg;
    g_font_dim  = g_font_reg;
    g_font_big  = font_load("sans:bold:size=20");
    if (!g_font_big) g_font_big = g_font_bold;
    g_font_mono = font_load("mono:size=11");
    if (!g_font_mono) g_font_mono = g_font_reg;

    XTextProperty wm_name;
    if (XStringListToTextProperty((char **)&title, 1, &wm_name))
        { XSetWMName(g_dpy, g_win, &wm_name); }

    return true;
}

void xui_quit(void) { g_quit = true; }

void xui_redraw(void) { g_dirty = true; }

int xui_text_height(void)
{
    XGlyphInfo gi;
    XftTextExtentsUtf8(g_dpy, g_font_reg, (const FcChar8 *)"Mg", 2, &gi);
    return gi.height + 4;
}

int xui_text_width(const char *text, const char *font)
{
    XftFont *f = font_of(font);
    XGlyphInfo gi;
    XftTextExtentsUtf8(g_dpy, f, (const FcChar8 *)text, strlen(text), &gi);
    return gi.xOff;
}

void xui_draw_text(int x, int y, const char *text, XuiColor color, const char *font)
{
    XRenderColor rc = {
        .red   = (unsigned short)(((color >> 16) & 0xff) * 0x101),
        .green = (unsigned short)(((color >> 8) & 0xff) * 0x101),
        .blue  = (unsigned short)((color & 0xff) * 0x101),
        .alpha = 0xffff,
    };
    XftColor c;
    XftColorAllocValue(g_dpy, DefaultVisual(g_dpy, g_scr),
                       DefaultColormap(g_dpy, g_scr), &rc, &c);
    XftFont *f = font_of(font);
    XftDrawStringUtf8(g_xft, &c, f, x, y,
                      (const FcChar8 *)text, strlen(text));
    XftColorFree(g_dpy, DefaultVisual(g_dpy, g_scr),
                 DefaultColormap(g_dpy, g_scr), &c);
}

/* ------------------------------------------------------------------ painting */

void xui_fill_rect(const XuiRect *r, XuiColor c)
{
    XSetForeground(g_dpy, g_gc, (c & 0x00ffffff) | ((c & 0xff000000) >> 8));
    XFillRectangle(g_dpy, g_buf, g_gc, r->x, r->y, r->w, r->h);
}

void xui_draw_rect(const XuiRect *r, XuiColor c)
{
    XSetForeground(g_dpy, g_gc, (c & 0x00ffffff) | ((c & 0xff000000) >> 8));
    XDrawRectangle(g_dpy, g_buf, g_gc, r->x, r->y, r->w, r->h);
}

void xui_clip_push(const XuiRect *r)
{
    XRectangle xr = { (short)r->x, (short)r->y, (unsigned short)r->w, (unsigned short)r->h };
    XSetClipRectangles(g_dpy, g_gc, 0, 0, &xr, 1, Unsorted);
    g_need_clip_reset = true;
}

void xui_clip_pop(void)
{
    XSetClipMask(g_dpy, g_gc, None);
}

bool xui_pt_in_rect(const XuiRect *r, int px, int py)
{
    return px >= r->x && px < r->x + r->w && py >= r->y && py < r->y + r->h;
}

/* expose internals for the map widget (polygon fills + line strips) */
void xui_x11_poly(const short *xy, int npts, XuiColor fill, XuiColor line)
{
    XSetForeground(g_dpy, g_gc, fill & 0x00ffffff);
    XFillPolygon(g_dpy, g_buf, g_gc, (XPoint *)(void *)xy, npts, Complex, CoordModeOrigin);
    if (line) {
        XSetForeground(g_dpy, g_gc, line & 0x00ffffff);
        XDrawLines(g_dpy, g_buf, g_gc, (XPoint *)(void *)xy, npts, CoordModeOrigin);
    }
}

Display *xui_display(void) { return g_dpy; }
Drawable xui_drawable(void) { return g_buf; }
GC xui_gc(void) { return g_gc; }
XftDraw *xui_xft_draw(void) { return g_xft; }

/* window id for XSendEvent-based smoke tests */
Window xui_win(void) { return g_win; }

/* motion hook: apps can observe pointer movement (the map needs hover) */
static void (*g_motion_hook)(int x, int y);
void xui_set_motion_hook(void (*fn)(int, int)) { g_motion_hook = fn; }

/* ------------------------------------------------------------------ widgets */

static XuiWidget *widget_new(XuiKind k)
{
    XuiWidget *w = xmalloc(sizeof *w);
    memset(w, 0, sizeof *w);
    w->kind = k;
    w->r = (XuiRect){ 0, 0, 100, 24 };
    w->row_h = 0;
    w->next = g_widgets;
    g_widgets = w;
    return w;
}

XuiWidget *xui_label(const char *text)
{
    XuiWidget *w = widget_new(XUI_LABEL);
    w->text = text;
    return w;
}

XuiWidget *xui_label_dim(const char *text)
{
    XuiWidget *w = xui_label(text);
    w->font = "d:";
    return w;
}

/* wrapped multi-line label: splits on words to fit width_px; text copied */
XuiWidget *xui_label_wrap(const char *text, int width_px)
{
    XuiWidget *w = widget_new(XUI_LABEL);
    /* measure with the regular font, keep words */
    char *copy = xstrdup(text);
    size_t cap = strlen(text) + 64, len = 0;
    char *out = xmalloc(cap);
    char *save = NULL;
    char *line = xstrdup("");
    char *word;
    for (word = strtok_r(copy, " ", &save); word; word = strtok_r(NULL, " ", &save)) {
        char *tryl = xasprintf("%s%s ", line, word);
        if (xui_text_width(tryl, NULL) > width_px && line[0]) {
            /* flush */
            snprintf(out + len, cap - len, "%s\n", str_trim(line));
            len += strlen(line) + 1;
            free(line);
            line = xasprintf("%s ", word);
        } else {
            free(line);
            line = tryl;
            continue;
        }
        free(tryl);
    }
    snprintf(out + len, cap - len, "%s", line);
    free(line);
    free(copy);
    w->buf = out;
    w->text = out;
    w->buf_len = cap;
    return w;
}

XuiWidget *xui_button(const char *text, XuiClickFn cb, void *user)
{
    XuiWidget *w = widget_new(XUI_BUTTON);
    w->text = text;
    w->on_click = cb;
    w->user = user;
    return w;
}

XuiWidget *xui_check(const char *text, bool on, XuiChangeFn cb, void *user)
{
    XuiWidget *w = widget_new(XUI_CHECK);
    w->text = text;
    w->on = on;
    w->on_change = cb;
    w->user = user;
    return w;
}

XuiWidget *xui_radio(const char *text, int group, bool on, XuiChangeFn cb, void *user)
{
    XuiWidget *w = widget_new(XUI_CHECK);
    w->kind = XUI_RADIO;
    w->text = text;
    w->group = group;
    w->on = on;
    w->on_change = cb;
    w->user = user;
    return w;
}

XuiWidget *xui_entry(const char *dflt, bool password)
{
    XuiWidget *w = widget_new(XUI_ENTRY);
    w->password = password;
    w->buf_len = 256;
    w->buf = xmalloc(w->buf_len);
    snprintf(w->buf, w->buf_len, "%s", dflt ? dflt : "");
    w->caret = strlen(w->buf);
    return w;
}

XuiWidget *xui_list(void)
{
    XuiWidget *w = widget_new(XUI_LIST);
    w->selected = -1;
    w->row_h = xui_text_height() + 6;
    return w;
}

XuiWidget *xui_progress(void)
{
    XuiWidget *w = widget_new(XUI_PROGRESS);
    return w;
}

XuiWidget *xui_custom(XuiDrawFn fn, int w_, int h_)
{
    XuiWidget *w = widget_new(XUI_CUSTOM);
    w->draw = fn;
    w->r.w = w_;
    w->r.h = h_;
    return w;
}

void xui_set_pos(XuiWidget *w, int x, int y)  { w->r.x = x; w->r.y = y; }
void xui_set_size(XuiWidget *w, int width, int height)
{
    w->r.w = width;
    w->r.h = height;
    if (w->kind == XUI_LIST) {
        w->row_h = xui_text_height() + 6;
    }
}
void xui_widget_set_hidden(XuiWidget *w, bool hide) { w->hidden = hide; }

void xui_widget_destroy_all(void)
{
    XuiWidget *w = g_widgets;
    while (w) {
        XuiWidget *n = w->next;
        if (w->buf && (w->kind == XUI_ENTRY || w->kind == XUI_LABEL)) free(w->buf);
        if (w->kind == XUI_LIST) {
            for (size_t i = 0; i < w->n_rows; i++) free(w->rows[i]);
            free(w->rows);
        }
        free(w);
        w = n;
    }
    g_widgets = NULL;
}

void xui_list_clear(XuiWidget *l)
{
    for (size_t i = 0; i < l->n_rows; i++) free(l->rows[i]);
    free(l->rows);
    l->rows = NULL;
    l->n_rows = 0;
    l->selected = -1;
    l->scroll = 0;
}

void xui_list_add(XuiWidget *l, const char *row)
{
    l->rows = xrealloc(l->rows, (l->n_rows + 1) * sizeof(char *));
    l->rows[l->n_rows++] = xstrdup(row);
}

void xui_list_select(XuiWidget *l, int index) { l->selected = index; }

const char *xui_entry_text(const XuiWidget *e) { return e->buf; }

void xui_entry_set_text(XuiWidget *e, const char *text)
{
    snprintf(e->buf, e->buf_len, "%s", text ? text : "");
    e->caret = strlen(e->buf);
}

/* ------------------------------------------------------------------ draw */

static void draw_widget(XuiWidget *w)
{
    if (w->hidden) return;
    XuiRect *r = &w->r;

    switch (w->kind) {
    case XUI_LABEL: {
        /* multi-line: honor embedded \n */
        int lh = xui_text_height();
        const char *p = w->text;
        int y = r->y + lh;
        while (p && *p) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            char *line = xstrndup(p, len);
            xui_draw_text(r->x, y, line, w->font ? UI_FG_DIM : UI_FG, w->font);
            free(line);
            y += lh;
            p = nl ? nl + 1 : NULL;
        }
        break;
    }
    case XUI_BUTTON: {
        XuiColor bg = w->hovered ? UI_BG_HOVER : UI_BG_PANEL;
        XuiColor border = w->hovered ? UI_ACCENT : UI_BORDER;
        if (w->disabled) { bg = UI_BG_PANEL; border = UI_BORDER; }
        xui_fill_rect(r, bg);
        xui_draw_rect(r, border);
        int tw = xui_text_width(w->text, NULL);
        int th = xui_text_height();
        XuiColor fg = w->disabled ? UI_FG_DIM : UI_FG;
        xui_draw_text(r->x + (r->w - tw) / 2, r->y + (r->h + th) / 2 - 3,
                      w->text, fg, NULL);
        break;
    }
    case XUI_CHECK:
    case XUI_RADIO: {
        /* box / circle */
        XuiRect box = { r->x, r->y + 2, 16, 16 };
        if (w->kind == XUI_CHECK) {
            xui_fill_rect(&box, w->on ? UI_ACCENT : UI_BG_INPUT);
            xui_draw_rect(&box, w->on ? UI_ACCENT_DK : UI_BORDER);
            if (w->on) {
                /* check mark */
                XSetForeground(g_dpy, g_gc, 0xffffff);
                XDrawLine(g_dpy, g_buf, g_gc, box.x + 3, box.y + 8, box.x + 6, box.y + 12);
                XDrawLine(g_dpy, g_buf, g_gc, box.x + 6, box.y + 12, box.x + 13, box.y + 4);
            }
        } else {
            XSetForeground(g_dpy, g_gc, w->on ? UI_ACCENT : UI_BG_INPUT);
            XFillArc(g_dpy, g_buf, g_gc, box.x, box.y, 16, 16, 0, 360 * 64);
            XSetForeground(g_dpy, g_gc, w->on ? UI_ACCENT_DK : UI_BORDER);
            XDrawArc(g_dpy, g_buf, g_gc, box.x, box.y, 16, 16, 0, 360 * 64);
            if (w->on) {
                XSetForeground(g_dpy, g_gc, 0xffffff);
                XFillArc(g_dpy, g_buf, g_gc, box.x + 5, box.y + 5, 6, 6, 0, 360 * 64);
            }
        }
        xui_draw_text(r->x + 26, r->y + xui_text_height() - 2, w->text,
                      w->disabled ? UI_FG_DIM : UI_FG, NULL);
        break;
    }
    case XUI_ENTRY: {
        xui_fill_rect(r, UI_BG_INPUT);
        xui_draw_rect(r, w->focused ? UI_ACCENT : UI_BORDER);
        /* masked display */
        char disp[300];
        if (w->password) {
            size_t n = strlen(w->buf);
            if (n > sizeof disp - 1) n = sizeof disp - 1;
            memset(disp, '*', n);
            disp[n] = '\0';
        } else {
            snprintf(disp, sizeof disp, "%s", w->buf);
        }
        xui_draw_text(r->x + 8, r->y + (r->h + xui_text_height()) / 2 - 2,
                      disp, UI_FG, NULL);
        /* caret */
        if (w->focused) {
            char pre[300];
            snprintf(pre, sizeof pre, "%s", w->password
                     ? (char[]){ 0 } : w->buf);   /* masked caret at end */
            int cx = r->x + 8 + (w->password ? (int)strlen(disp) * 8
                              : xui_text_width(pre, NULL));
            XSetForeground(g_dpy, g_gc, UI_ACCENT);
            XFillRectangle(g_dpy, g_buf, g_gc, cx, r->y + 6, 1, r->h - 12);
        }
        break;
    }
    case XUI_LIST: {
        xui_fill_rect(r, UI_BG_PANEL);
        xui_draw_rect(r, UI_BORDER);
        int visible = (r->h - 8) / w->row_h;
        int lh = w->row_h;
        for (int i = 0; i < visible; i++) {
            int idx = w->scroll + i;
            if (idx >= (int)w->n_rows) break;
            XuiRect row = { r->x + 2, r->y + 4 + i * lh, r->w - 4, lh };
            if (idx == w->selected) xui_fill_rect(&row, UI_ACCENT_DK);
            else if (w->hovered && (w->caret == idx)) xui_fill_rect(&row, UI_BG_HOVER);
            xui_draw_text(row.x + 8, row.y + lh - 6, w->rows[idx],
                          idx == w->selected ? UI_FG : UI_FG, NULL);
        }
        /* scrollbar hint */
        if (w->n_rows > (size_t)visible && visible > 0) {
            int bar_h = r->h * visible / (int)w->n_rows;
            int bar_y = r->y + (r->h - bar_h) * w->scroll / (int)w->n_rows;
            XuiRect bar = { r->x + r->w - 6, bar_y, 4, bar_h };
            xui_fill_rect(&bar, UI_BORDER);
        }
        break;
    }
    case XUI_PROGRESS: {
        xui_fill_rect(r, UI_BG_INPUT);
        XuiRect fill = { r->x + 2, r->y + 2,
                         (r->w - 4) * (w->progress < 0 ? 0 :
                                       w->progress > 1000 ? 1000 : w->progress) / 1000,
                         r->h - 4 };
        xui_fill_rect(&fill, UI_ACCENT);
        xui_draw_rect(r, UI_BORDER);
        break;
    }
    case XUI_MAP:
        /* worldmap.c installs its draw through XUI_CUSTOM normally */
        break;
    case XUI_CUSTOM:
        if (w->draw) w->draw(w);
        break;
    }
}

static void paint_all(void)
{
    XuiRect full = { 0, 0, g_w, g_h };
    xui_fill_rect(&full, UI_BG);

    /* draw back-to-front: list was prepended, so iterate reversed */
    size_t n = 0;
    for (XuiWidget *w = g_widgets; w; w = w->next) n++;
    XuiWidget **order = xmalloc(n * sizeof *order);
    size_t i = 0;
    for (XuiWidget *w = g_widgets; w; w = w->next) order[i++] = w;
    for (size_t k = n; k > 0; k--) draw_widget(order[k - 1]);
    free(order);

    if (g_need_clip_reset) { xui_clip_pop(); g_need_clip_reset = false; }
}

/* ------------------------------------------------------------------ events */

static XuiWidget *widget_at(int x, int y, bool (*pred)(const XuiWidget *))
{
    /* topmost first (list is prepend) */
    for (XuiWidget *w = g_widgets; w; w = w->next) {
        if (w->hidden) continue;
        if (pred && !pred(w)) continue;
        if (xui_pt_in_rect(&w->r, x, y)) return w;
    }
    return NULL;
}

static bool clickable(const XuiWidget *w)
{
    return !w->disabled && (w->kind == XUI_BUTTON || w->kind == XUI_CHECK ||
                            w->kind == XUI_RADIO || w->kind == XUI_LIST ||
                            w->kind == XUI_ENTRY ||
                            w->kind == XUI_MAP || w->kind == XUI_CUSTOM);
}

static bool keyable(const XuiWidget *w)
{
    return w->kind == XUI_ENTRY && !w->disabled;
}

static void radio_select(XuiWidget *w)
{
    for (XuiWidget *o = g_widgets; o; o = o->next) {
        if (o->kind == XUI_RADIO && o->group == w->group && o != w) o->on = false;
    }
    w->on = true;
}

static void handle_button(XButtonEvent *e)
{
    XuiWidget *w = widget_at(e->x, e->y, clickable);
    if (!w) {
        /* clicking elsewhere: clear entry focus */
        for (XuiWidget *q = g_widgets; q; q = q->next) q->focused = false;
        return;
    }
    w->click_x = e->x;
    w->click_y = e->y;
    switch (w->kind) {
    case XUI_ENTRY: {
        /* entries take focus when clicked; others lose it */
        for (XuiWidget *q = g_widgets; q; q = q->next)
            q->focused = (q == w);
        g_dirty = true;
        break;
    }
    case XUI_BUTTON:
        if (w->on_click) w->on_click(w, w->user);
        break;
    case XUI_CHECK:
        w->on = !w->on;
        if (w->on_change) w->on_change(w, w->user);
        break;
    case XUI_RADIO:
        radio_select(w);
        if (w->on_change) w->on_change(w, w->user);
        break;
    case XUI_LIST: {
        int row = (e->y - w->r.y - 4) / w->row_h + w->scroll;
        if (row >= 0 && row < (int)w->n_rows) {
            w->selected = row;
            if (w->on_change) w->on_change(w, w->user);
        }
        break;
    }
    case XUI_MAP:
    case XUI_CUSTOM:
        /* map/custom: pass raw click through the click callback */
        if (w->on_click) w->on_click(w, w->user);
        break;
    default:
        break;
    }
    g_dirty = true;
}

static void handle_key(XKeyEvent *e)
{
    KeySym ks = XLookupKeysym(e, 0);
    /* focus entry: the FOCUSED one (set by clicking); fall back to the only
     * visible entry on pages with exactly one */
    XuiWidget *target = NULL;
    int n_visible = 0;
    XuiWidget *only = NULL;
    for (XuiWidget *w = g_widgets; w; w = w->next) {
        if (!keyable(w) || w->hidden) continue;
        n_visible++;
        only = w;
        if (w->focused) { target = w; break; }
    }
    if (!target && n_visible == 1) target = only;

    if (e->type == KeyPress) {
        if (ks == XK_Escape) { xui_quit(); return; }
        if (target) {
            char buf[8] = { 0 };
            int n = XLookupString(e, buf, sizeof buf - 1, NULL, NULL);
            size_t len = strlen(target->buf);
            if (ks == XK_BackSpace) {
                if (target->caret > 0) {
                    memmove(target->buf + target->caret - 1,
                            target->buf + target->caret,
                            len - target->caret + 1);
                    target->caret--;
                }
            } else if (ks == XK_Delete) {
                if (target->caret < (int)len)
                    memmove(target->buf + target->caret,
                            target->buf + target->caret + 1,
                            len - target->caret);
            } else if (ks == XK_Left && target->caret > 0) {
                target->caret--;
            } else if (ks == XK_Right && target->caret < (int)len) {
                target->caret++;
            } else if (n > 0 && buf[0] >= 32 && len + 1 < target->buf_len - 1) {
                memmove(target->buf + target->caret + 1,
                        target->buf + target->caret,
                        len - target->caret + 1);
                target->buf[target->caret] = buf[0];
                target->caret++;
                target->buf[len + 1] = '\0';
            }
            if (target->on_change) target->on_change(target, target->user);
            g_dirty = true;
        }
    }
}

/* ------------------------------------------------------------------ main loop */

void xui_test_hook_install(void (*fn)(void))
{
    g_test_hook = fn;
}

void xui_run(void)
{
    int xfd = ConnectionNumber(g_dpy);
    while (!g_quit) {
        /* paint first, then wait */
        if (g_dirty) {
            paint_all();
            XCopyArea(g_dpy, g_buf, g_win, g_gc, 0, 0, g_w, g_h, 0, 0);
            XFlush(g_dpy);
            g_dirty = false;
        }

        if (g_test_hook) { g_test_hook(); continue; }   /* scripted mode */

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(xfd, &rfds);
        int maxfd = xfd;
        int timeout_ms = 300;
        if (g_app && g_app->extra_fd >= 0) {
            FD_SET(g_app->extra_fd, &rfds);
            if (g_app->extra_fd > maxfd) maxfd = g_app->extra_fd;
            timeout_ms = 60;
        }
        struct timeval tv = { .tv_sec = timeout_ms / 1000,
                              .tv_usec = (timeout_ms % 1000) * 1000 };
        int rc = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (rc < 0 && errno != EINTR) break;

        if (g_app && g_app->extra_fd >= 0 && FD_ISSET(g_app->extra_fd, &rfds)) {
            if (g_app->on_ipc) g_app->on_ipc(g_app->ipc_user);
            g_dirty = true;
        }

        while (XPending(g_dpy)) {
            XEvent ev;
            XNextEvent(g_dpy, &ev);
            switch (ev.type) {
            case Expose:
                if (ev.xexpose.count == 0) g_dirty = true;
                break;
            case ConfigureNotify:
                g_w = ev.xconfigure.width;
                g_h = ev.xconfigure.height;
                XFreePixmap(g_dpy, g_buf);
                g_buf = XCreatePixmap(g_dpy, g_win, g_w, g_h,
                                      DefaultDepth(g_dpy, g_scr));
                XftDrawChange(g_xft, g_buf);
                g_dirty = true;
                break;
            case MotionNotify: {
                if (g_motion_hook) g_motion_hook(ev.xmotion.x, ev.xmotion.y);
                XuiWidget *w = widget_at(ev.xmotion.x, ev.xmotion.y, clickable);
                bool changed = false;
                for (XuiWidget *q = g_widgets; q; q = q->next) {
                    bool hov = (q == w);
                    if (q->hovered != hov) changed = true;
                    q->hovered = hov;
                }
                if (changed) g_dirty = true;
                break;
            }
            case ButtonPress:
                handle_button(&ev.xbutton);
                break;
            case KeyPress:
            case KeyRelease:
                handle_key(&ev.xkey);
                break;
            default:
                break;
            }
        }
    }
    XFlush(g_dpy);
}

/* the map widget needs polygon + drawable access; exposed via xui_int.h */
#include "xui_int.h"
