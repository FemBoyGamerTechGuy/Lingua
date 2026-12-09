/*
 * xui.h — Lingua's mini X11/Xft toolkit for the installer GUI.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Why hand-rolled X11 (see docs/PHASE2-GUI.md):
 * the live ISO must stay tiny and dependency-light. libX11 + libXft +
 * fontconfig are ~2 MiB total and exist everywhere; GTK4/Qt do not fit the
 * "own the whole stack" goal of this project. xui provides exactly the
 * widgets an installer wizard needs and nothing else.
 *
 * Event model: xui_run() integrates with select() on the X connection fd
 * plus one app-supplied fd (used by the GUI to poll the linguad socket),
 * so IPC replies drive UI updates without threads.
 */
#ifndef LINGUA_XUI_H
#define LINGUA_XUI_H

#include <stdbool.h>
#include <stdint.h>

#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>

/* ---------------------------------------------------------------- colors */
typedef uint32_t XuiColor;

#define UI_BG        0x10141au     /* deep slate */
#define UI_BG_PANEL  0x1a2028u
#define UI_BG_INPUT  0x232b36u
#define UI_BG_HOVER  0x2a3442u
#define UI_BORDER    0x3a4656u
#define UI_FG        0xe8ecf2u     /* near-white */
#define UI_FG_DIM    0x8a95a5u
#define UI_ACCENT    0x4f9cf9u     /* Lingua blue */
#define UI_ACCENT_DK 0x2f6cbcu
#define UI_OK        0x3fc98au
#define UI_WARN      0xf0b429u
#define UI_ERR       0xf0506eu
#define UI_MAP_SEA   0x0d1622u
#define UI_MAP_LAND  0x2f3f55u
#define UI_MAP_HOVER 0x4f9cf9u
#define UI_MAP_SEL   0x3fc98au

/* ---------------------------------------------------------------- rects */
typedef struct { int x, y, w, h; } XuiRect;

bool xui_pt_in_rect(const XuiRect *r, int px, int py);

/* ---------------------------------------------------------------- widgets */

typedef enum {
    XUI_LABEL,
    XUI_BUTTON,
    XUI_CHECK,          /* checkbox */
    XUI_RADIO,
    XUI_ENTRY,           /* single-line text input (password mode supported) */
    XUI_LIST,            /* scrollable list with rows */
    XUI_PROGRESS,        /* progress bar (0..1000) */
    XUI_MAP,             /* world map (special, see worldmap.h) */
    XUI_CUSTOM           /* app draws via draw callback */
} XuiKind;

typedef struct XuiWidget XuiWidget;

typedef void (*XuiDrawFn)(XuiWidget *w);              /* paint, X11 prim only */
typedef void (*XuiClickFn)(XuiWidget *w, void *user);  /* button 1 press */
typedef void (*XuiChangeFn)(XuiWidget *w, void *user); /* state/text changed */

struct XuiWidget {
    XuiKind       kind;
    XuiRect       r;
    const char   *text;          /* label / button / row template */
    bool          on;            /* check/radio state */
    int           group;          /* radio group id */
    bool          hidden;
    bool          disabled;
    bool          password;        /* entry: mask input */
    bool          focused;         /* entry */
    char         *buf;             /* entry buffer (owned) */
    size_t        buf_len;
    int           caret;           /* entry: cursor position in chars */
    const char   *font;             /* Xft font spec override or NULL */

    /* LIST */
    char       **rows;             /* owned copies */
    size_t       n_rows;
    int          selected;         /* -1 = none */
    int          scroll;           /* first visible row */
    int          row_h;

    /* PROGRESS */
    int          progress;          /* 0..1000 */

    /* MAP */
    void        *map;               /* WorldMap* opaque */

    /* last click position (widget space) for MAP/CUSTOM handlers */
    int          click_x, click_y;

    /* callbacks */
    XuiClickFn   on_click;
    XuiChangeFn  on_change;
    void        *user;

    XuiDrawFn    draw;              /* XUI_CUSTOM */

    /* internal */
    bool         hovered;
    XuiWidget  *next;               /* sibling list */
};

/* ---------------------------------------------------------------- app */

typedef struct {
    int  (*on_idle)(void *user);   /* return >0 ms to request next wake, -1 = never */
    void *idle_user;
    int   extra_fd;                /* linguad socket or -1; readable -> on_ipc */
    void (*on_ipc)(void *user);
    void *ipc_user;
} XuiApp;

bool xui_init(XuiApp *app, int width, int height, const char *title);
void xui_run(void);                 /* main loop until xui_quit() */
void xui_quit(void);
void xui_redraw(void);              /* coalesced Expose */

/* widget creation (all return widgets owned by xui; freed on exit) */
XuiWidget *xui_label(const char *text);
XuiWidget *xui_label_dim(const char *text);           /* dim variant */
XuiWidget *xui_label_wrap(const char *text, int width_px);  /* wraps; owns copy */
XuiWidget *xui_button(const char *text, XuiClickFn cb, void *user);
XuiWidget *xui_check(const char *text, bool on, XuiChangeFn cb, void *user);
XuiWidget *xui_radio(const char *text, int group, bool on, XuiChangeFn cb, void *user);
XuiWidget *xui_entry(const char *dflt, bool password);
XuiWidget *xui_list(void);
XuiWidget *xui_progress(void);
XuiWidget *xui_custom(XuiDrawFn fn, int w, int h);

void xui_set_pos(XuiWidget *w, int x, int y);
void xui_set_size(XuiWidget *w, int width, int height);
void xui_widget_set_hidden(XuiWidget *w, bool hide);
void xui_widget_destroy_all(void);

/* list API */
void xui_list_clear(XuiWidget *l);
void xui_list_add(XuiWidget *l, const char *row);
void xui_list_select(XuiWidget *l, int index);

/* entry API */
const char *xui_entry_text(const XuiWidget *e);
void xui_entry_set_text(XuiWidget *e, const char *text);

/* helpers used by widgets + map */
void xui_color_set(XuiColor c);
void xui_fill_rect(const XuiRect *r, XuiColor c);
void xui_draw_rect(const XuiRect *r, XuiColor c);      /* 1px outline */
void xui_draw_text(int x, int y, const char *text, XuiColor color, const char *font);
int  xui_text_width(const char *text, const char *font);
int  xui_text_height(void);
void xui_clip_push(const XuiRect *r);
void xui_clip_pop(void);

/* test hook: when installed, xui_run calls fn instead of blocking on X
 * events — used by scripts/gui-smoke.sh via the scripted driver */
void xui_test_hook_install(void (*fn)(void));

/* world map pointer bridge: wizard forwards MotionNotify in window coords */
struct WorldMap;
void wmap_notify_pointer(int win_x, int win_y);

/* smoke-test hooks (XSendEvent targeting, pointer observation) */
Window xui_win(void);
void xui_set_motion_hook(void (*fn)(int, int));

#endif
