/*
 * wizard.c — the 12-page Lingua installer GUI (unprivileged X11 client).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Runs as a normal user; every privileged thing happens in linguad over
 * the JSON protocol (docs/PROTOCOL.md).  Page flow mirrors the CLI wizard
 * and docs/PHASE2-GUI.md:
 *
 *  welcome -> network -> map(country->timezone) -> distro -> desktop ->
 *  nvidia -> repos -> account -> storage -> bootloader -> summary ->
 *  progress -> done
 */
#include "wizard.h"
#include "worldmap.h"
#include "worldmap_data.h"
#include "xui_int.h"
#include "../backend/bootloader.h"
#include "../backend/catalog.h"
#include "../common/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

WizardState W;

/* LUKS passphrase entries, owned by the storage page (see page_storage) */
static XuiWidget *g_luks_pw, *g_luks_pw2;

/* privilege escalation handlers (phase 4; defined with the account page) */
static void esc_tool_pick(XuiWidget *l, void *user);
static void esc_priv_toggle(XuiWidget *w, void *user);
static void esc_pwless_toggle(XuiWidget *w, void *user);
static XuiWidget *g_esc_pwless_warn;

/* ------------------------------------------------------------- helpers */

static void header(const char *title, const char *subtitle)
{
    xui_draw_text(40, 52, "Lingua", UI_ACCENT, "g:");
    char ver[64];
    snprintf(ver, sizeof ver, "%s", LINGUA_VERSION);
    xui_draw_text(160, 52, ver, UI_FG_DIM, NULL);
    if (!title) return;
    xui_draw_text(40, 86, title, UI_FG, "b:");
    if (subtitle) xui_draw_text(40, 104, subtitle, UI_FG_DIM, NULL);
}


/* xui callback wrappers (XuiClickFn signature) */
static void wiz_back_cb(XuiWidget *w, void *user) { (void)w; (void)user; wiz_back(); }
static void wiz_next_cb(XuiWidget *w, void *user) { (void)w; (void)user; wiz_next(); }

/* standard nav row: Back on the left, Next/Install on the right */
static void nav_row(const char *next_label, XuiClickFn next_cb)
{
    XuiWidget *b = xui_button(next_label, next_cb, NULL);
    xui_set_pos(b, 1024 - 40 - 130, 768 - 56);
    xui_set_size(b, 130, 34);
    XuiWidget *back = xui_button("Back", wiz_back_cb, NULL);
    xui_set_pos(back, 40, 768 - 56);
    xui_set_size(back, 100, 34);
    if (W.page == PAGE_WELCOME) xui_widget_set_hidden(back, true);
}

/* status line for page-level validation errors (drawn by paint hook) */
static char *g_page_error;

static void page_error_set(const char *msg)
{
    free(g_page_error);
    g_page_error = msg ? xstrdup(msg) : NULL;
    xui_redraw();
}

/* ------------------------------------------------------------- widget cache */

/* Widgets are rebuilt per page: simplest correct approach — destroy all
 * and create the current page's set.  xui draws back-to-front so order is
 * fine, and per-page rebuild matches wizard semantics exactly. */
static struct {
    XuiWidget *header_custom;
    XuiWidget *err_custom;
} P;

/* forward decls of page builders */
static void page_welcome(void);
static void page_network(void);
static void page_map(void);
static void page_distro(void);
static void page_desktop(void);
static void page_nvidia(void);
static void page_repos(void);
static void page_account(void);
static void page_storage(void);
static void page_boot(void);
static void page_summary(void);
static void page_progress(void);

static void (*page_builders[PAGE_COUNT])(void) = {
    [PAGE_WELCOME]  = page_welcome,
    [PAGE_NETWORK]  = page_network,
    [PAGE_MAP]      = page_map,
    [PAGE_DISTRO]   = page_distro,
    [PAGE_DESKTOP]  = page_desktop,
    [PAGE_NVIDIA]   = page_nvidia,
    [PAGE_REPOS]    = page_repos,
    [PAGE_ACCOUNT]  = page_account,
    [PAGE_STORAGE]  = page_storage,
    [PAGE_BOOT]     = page_boot,
    [PAGE_SUMMARY]  = page_summary,
    [PAGE_PROGRESS] = page_progress,
};

static const char *page_titles[PAGE_COUNT] = {
    "Welcome to Lingua",
    "Network",
    "Where do you live?",
    "Choose your distribution",
    "Desktop environment",
    "NVIDIA graphics driver",
    "Repositories",
    "Your account",
    "Storage",
    "Bootloader",
    "Summary",
    "Installing",
};

/* page header as a custom widget (draw callbacks keep paint correct) */
static void draw_header_generic(XuiWidget *w)
{
    int idx = (int)(intptr_t)w->user;
    const char *sub = NULL;
    /* subtitles per page, kept close to the titles */
    static const char *subs[PAGE_COUNT] = {
        [PAGE_NETWORK] = "The installer downloads everything from distro mirrors.",
        [PAGE_MAP] = "Click your country — the timezone follows automatically.",
        [PAGE_DISTRO] = "Repositories, drivers and desktops adapt to your pick.",
        [PAGE_DESKTOP] = "Only the choices your distro offers are shown.",
        [PAGE_NVIDIA] = "Pick the branch that matches your GPU.",
        [PAGE_REPOS] = "Choices adapt to your distro; (i) marks NVIDIA needs.",
        [PAGE_ACCOUNT] = "Passwords are stored as crypt hashes, never plaintext.",
        [PAGE_STORAGE] = "Guided wipes the disk automatically.",
        [PAGE_BOOT] = "BIOS support is limited: GRUB and Limine only.",
        [PAGE_SUMMARY] = "Review carefully before installing.",
        [PAGE_PROGRESS] = "Downloading from the network — do not power off.",
    };
    sub = subs[idx];
    xui_draw_text(40, 52, "Lingua", UI_ACCENT, "g:");
    xui_draw_text(160, 52, LINGUA_VERSION, UI_FG_DIM, NULL);
    xui_draw_text(40, 86, page_titles[idx], UI_FG, "b:");
    if (sub) xui_draw_text(40, 104, sub, UI_FG_DIM, NULL);
    /* draw page-level error below the header when present */
    if (g_page_error)
        xui_draw_text(40, 768 - 100, g_page_error, UI_ERR, NULL);
}

static XuiWidget *page_header(void)
{
    XuiWidget *h = xui_custom(draw_header_generic, 1024, 130);
    xui_set_pos(h, 0, 0);
    h->user = (void *)(intptr_t)W.page;
    return h;
}

/* ------------------------------------------------------------- navigation */

void wiz_refresh(void)
{
    xui_widget_destroy_all();
    memset(&P, 0, sizeof P);
    page_error_set(NULL);
    page_builders[W.page]();
    xui_redraw();
}

void wiz_next(void)
{
    char *err = wiz_validate_current();
    if (err) {
        page_error_set(err);
        free(err);
        return;
    }
    if (W.page < PAGE_COUNT - 1) {
        W.page++;
        wiz_refresh();
    }
}

void wiz_back(void)
{
    if (W.page > 0) {
        W.page--;
        wiz_refresh();
    }
}

void wiz_goto(int page)
{
    if (page >= 0 && page < PAGE_COUNT) {
        W.page = page;
        wiz_refresh();
    }
}

static bool acct_hash_password(void);   /* defined with the account page */

char *wiz_validate_current(void)
{
    switch (W.page) {
    case PAGE_ACCOUNT:
        if (!W.profile.username[0]) return xasprintf("Enter a username.");
        if (!W.profile.password_hash[0] && !W.profile.set_root_password) {
            if (!acct_hash_password())
                return xasprintf("Enter a password (twice).");
        }
        break;
    case PAGE_STORAGE: {
        if (!W.profile.target_disk[0])
            return xasprintf("Select a target disk.");
        if (W.profile.encrypt) {
            if (!g_luks_pw || !xui_entry_text(g_luks_pw)[0])
                return xasprintf("Enter a disk passphrase (it unlocks the disk at boot).");
            if (!g_luks_pw2 || strcmp(xui_entry_text(g_luks_pw),
                                      xui_entry_text(g_luks_pw2)) != 0)
                return xasprintf("The disk passphrases do not match.");
            /* stash into the profile (socket-only field; never exported) */
            snprintf(W.profile.luks_passphrase, sizeof W.profile.luks_passphrase,
                     "%s", xui_entry_text(g_luks_pw));
            W.profile.luks_pass_set = true;
        }
        break;
    }
    case PAGE_BOOT:
        if (!W.uefi && (W.profile.bootloader == BOOTLOADER_SYSTEMD_BOOT ||
                        W.profile.bootloader == BOOTLOADER_EFISTUB))
            return xasprintf("systemd-boot and EFISTUB need UEFI; "
                             "BIOS systems support GRUB or Limine.");
        break;
    default:
        break;
    }
    return NULL;
}

/* ================================================================ WELCOME */

static void welcome_start(XuiWidget *w, void *user)
{
    (void)w; (void)user;
    wiz_goto(PAGE_NETWORK);
}

static void draw_welcome(XuiWidget *w)
{
    (void)w;
    header("Welcome to Lingua", "One ISO. Every distro.");
    int y = 160;
    char line[256];
    snprintf(line, sizeof line, "Installer version %s — kernel %s live ISO",
             LINGUA_VERSION, LINGUA_KERNEL_VER);
    xui_draw_text(60, y, line, UI_FG, NULL); y += 30;

    if (W.daemon_version)
        snprintf(line, sizeof line, "Backend connected (linguad %s)", W.daemon_version);
    else
        snprintf(line, sizeof line, "Backend: NOT connected — start linguad");
    xui_draw_text(60, y, line, W.daemon_version ? UI_FG_DIM : UI_ERR, NULL);
    y += 30;

    snprintf(line, sizeof line, "Firmware: %s    Environment: %s",
             W.uefi ? "UEFI" : "BIOS (MBR)",
             W.is_vm ? "virtual machine" : "PHYSICAL HARDWARE");
    xui_draw_text(60, y, line, W.is_vm ? UI_FG_DIM : UI_ERR, NULL);
    y += 44;

    xui_draw_text(60, y, "This wizard installs Debian, Ubuntu, Arch, Fedora, Void or NixOS", UI_FG_DIM, NULL); y += 22;
    xui_draw_text(60, y, "strictly from the network. Nothing is installed from the ISO.", UI_FG_DIM, NULL); y += 22;
    xui_draw_text(60, y, "Phase 1 targets virtual machines only.", UI_FG_DIM, NULL); y += 40;

    if (!W.is_vm) {
        xui_draw_text(60, y, "This machine does not look like a VM — the installer will REFUSE", UI_ERR, NULL); y += 22;
        xui_draw_text(60, y, "to touch its disks. Develop inside QEMU/KVM (scripts/run-qemu.sh).", UI_ERR, NULL); y += 22;
    }
    xui_draw_text(60, 768 - 40, "Lingua is VM-only in phase 1 — never run it on hardware you care about.", UI_FG_DIM, NULL);
}

static void page_welcome(void)
{
    XuiWidget *c = xui_custom(draw_welcome, 1024, 768);
    (void)c;
    XuiWidget *start = xui_button("Get started", welcome_start, NULL);
    xui_set_pos(start, 1024 - 40 - 130, 768 - 56);
    xui_set_size(start, 130, 34);
}

/* ================================================================ NETWORK */

static char **g_wifi_rows;    /* ownership: xui list */

static void network_connect_hidden(XuiWidget *w, void *user)
{
    (void)w; (void)user;
}

static void network_rescan(XuiWidget *w, void *user)
{
    (void)w; (void)user;
    wiz_refresh();
}

static void wifi_pick(XuiWidget *l, void *user)
{
    (void)user;
    int row = l->selected;
    if (row < 0) return;
    /* rows are "SSID  |  signal dBm  |  security" — parse the SSID */
    char ssid[128];
    snprintf(ssid, sizeof ssid, "%s", l->rows[row]);
    char *pipe = strchr(ssid, '|');
    if (pipe) *pipe = '\0';
    str_trim(ssid);
    snprintf(W.profile.wifi_ssid, sizeof W.profile.wifi_ssid, "%.63s", ssid);
}

static void draw_network(XuiWidget *w)
{
    (void)w;
    header("Network", "The installer downloads everything from distro mirrors.");
    int y = 150;
    if (W.online) {
        xui_draw_text(60, y, "Connected to the internet.", UI_OK, "b:");
    } else {
        xui_draw_text(60, y, "No connection yet.", UI_WARN, "b:");
    }
    y += 36;
    xui_draw_text(60, y, "Wi-Fi networks (strongest first):", UI_FG_DIM, NULL);
    (void)y;
}

static XuiWidget *g_mirror_list;
static void mirror_results(XuiWidget *l, void *user)
{
    (void)user;
    if (l->selected < 0) return;
    /* row: "latency  url" — url starts after the fixed-width latency column */
    const char *row = l->rows[l->selected];
    const char *url = strchr(row, '|');
    if (!url) return;
    url++;
    while (*url == ' ') url++;
    snprintf(W.profile.mirror, sizeof W.profile.mirror, "%s", url);
}

static void mirror_test_click(XuiWidget *w, void *user)
{
    (void)w; (void)user;
    if (!g_mirror_list) return;
    char extra[64];
    snprintf(extra, sizeof extra, "\"distro\":\"%s\"", W.profile.distro[0] ?
             W.profile.distro : "debian");
    JValue *r = rpc("mirrors_test", extra);
    xui_list_clear(g_mirror_list);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *ms = json_obj_get(r, "mirrors");
        if (ms) {
            for (size_t i = 0; i < ms->n; i++) {
                double ms_ = json_obj_get_num(ms->items[i], "latencyMs", -1);
                char row[340];
                if (ms_ < 0)
                    snprintf(row, sizeof row, "   --    | %s",
                             json_obj_get_str(ms->items[i], "url", "?"));
                else
                    snprintf(row, sizeof row, "%6.0f ms | %s", ms_,
                             json_obj_get_str(ms->items[i], "url", "?"));
                xui_list_add(g_mirror_list, row);
            }
        }
    } else {
        xui_list_add(g_mirror_list, "mirror test failed");
    }
    json_free(r);
    xui_redraw();
}

static void page_network(void)
{
    XuiWidget *c = xui_custom(draw_network, 1024, 768);
    (void)c;

    /* mirror speed test (phase 3): default = no override */
    XuiWidget *mt = xui_label_dim("Mirror speed test (optional — default is automatic):");
    xui_set_pos(mt, 700, 380);
    g_mirror_list = xui_list();
    xui_set_pos(g_mirror_list, 700, 400);
    xui_set_size(g_mirror_list, 280, 130);
    xui_list_add(g_mirror_list, "(press Test to probe mirrors)");
    g_mirror_list->on_change = mirror_results;
    XuiWidget *mb = xui_button("Test mirrors", mirror_test_click, NULL);
    xui_set_pos(mb, 700, 540);
    xui_set_size(mb, 130, 30);

    JValue *r = rpc("net_online", NULL);
    W.online = r && json_obj_get_bool(r, "online", false);
    json_free(r);

    XuiWidget *list = xui_list();
    xui_set_pos(list, 60, 210);
    xui_set_size(list, 620, 320);
    g_wifi_rows = NULL;
    r = rpc("wifi_scan", NULL);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *nets = json_obj_get(r, "nets");
        if (nets) {
            for (size_t i = 0; i < nets->n; i++) {
                char row[256];
                snprintf(row, sizeof row, "%-28s | %4d dBm | %s",
                         json_obj_get_str(nets->items[i], "ssid", "?"),
                         (int)json_obj_get_num(nets->items[i], "signalDbm", -100),
                         json_obj_get_str(nets->items[i], "security", "?"));
                xui_list_add(list, row);
            }
        }
    } else {
        xui_list_add(list, "(no wireless interface — ethernet only)");
    }
    json_free(r);
    list->on_change = wifi_pick;

    /* password entry + connect */
    XuiWidget *pw = xui_entry("", true);
    xui_set_pos(pw, 700, 210);
    xui_set_size(pw, 280, 30);
    XuiWidget *conn = xui_button("Connect", network_rescan, NULL);   /* reuses rescan -> refresh */
    xui_set_pos(conn, 700, 250);
    xui_set_size(conn, 120, 30);
    XuiWidget *rescan = xui_button("Rescan", network_rescan, NULL);
    xui_set_pos(rescan, 700, 290);
    xui_set_size(rescan, 120, 30);

    nav_row("Next", wiz_next_cb);
    (void)network_connect_hidden;
}

/* ================================================================ MAP */

static WorldMap *g_map;

static void map_country_picked(const char *cc, const char *name, void *user)
{
    (void)user;
    snprintf(W.profile.country_code, sizeof W.profile.country_code, "%s", cc);
    /* default zone for the picked country via the daemon */
    char extra[128];
    snprintf(extra, sizeof extra, "\"country\":\"%s\"", cc);
    JValue *r = rpc("zones_for", extra);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *zones = json_obj_get(r, "zones");
        if (zones && zones->n > 0)
            snprintf(W.profile.timezone, sizeof W.profile.timezone,
                     "%s", zones->items[0]->string);
    }
    json_free(r);
    xui_redraw();
    (void)name;
}

static void map_reset(XuiWidget *w, void *user)
{
    (void)w; (void)user;
    wmap_reset_view(g_map);
}

static void draw_map_page(XuiWidget *w)
{
    (void)w;
    header("Where do you live?",
           "Click your country — the timezone follows automatically.");
    /* selection readout under the map */
    char buf[128];
    if (W.profile.country_code[0])
        snprintf(buf, sizeof buf, "Country: %s   Timezone: %s",
                 W.profile.country_code, W.profile.timezone);
    else
        snprintf(buf, sizeof buf, "No country selected yet.");
    xui_draw_text(60, 640, buf, UI_FG, "b:");
}

static void page_map(void)
{
    XuiWidget *c = xui_custom(draw_map_page, 1024, 768);
    (void)c;
    XuiWidget *slot = xui_custom(NULL, 900, 400);
    xui_set_pos(slot, 60, 140);
    g_map = wmap_create(slot, W.profile.country_code);
    wmap_on_select(g_map, map_country_picked, NULL);

    XuiWidget *reset = xui_button("Reset view", map_reset, NULL);
    xui_set_pos(reset, 60, 660);
    xui_set_size(reset, 110, 30);

    nav_row("Next", wiz_next_cb);
}

/* ================================================================ DISTRO */

static void distro_pick(XuiWidget *l, void *user)
{
    (void)user;
    /* rows built as "id — name"; take the id */
    char buf[128];
    snprintf(buf, sizeof buf, "%s", l->rows[l->selected >= 0 ? l->selected : 0]);
    char *dash = strchr(buf, ' ');
    if (dash) *dash = '\0';
    /* reset distro-dependent choices */
    profile_defaults(&W.profile, buf);
    /* a device preset may have switched the distro (e.g. deck -> arch):
     * re-apply it so its choices survive the reset */
    if (W.profile.device_preset[0]) {
        char *perr = NULL;
        char saved[32];
        snprintf(saved, sizeof saved, "%s", W.profile.device_preset);
        profile_apply_preset(&W.profile, saved, &perr);
        free(perr);
    }
    wiz_refresh();
}

static void preset_pick(XuiWidget *l, void *user)
{
    (void)user;
    if (l->selected < 0) return;
    /* rows: "none     — keep my choices" / "steam-deck — Steam Deck (..." */
    char buf[160];
    snprintf(buf, sizeof buf, "%s", l->rows[l->selected]);
    char *dash = strchr(buf, ' ');
    if (dash) *dash = '\0';
    if (str_ieq(buf, "none")) {
        W.profile.device_preset[0] = '\0';
        W.profile.handheld_scaling = false;
    } else {
        char *perr = NULL;
        if (profile_apply_preset(&W.profile, buf, &perr)) {
            snprintf(W.profile.device_preset, sizeof W.profile.device_preset,
                     "%.31s", buf);
        } else {
            free(perr);
        }
    }
    wiz_refresh();
}

static void draw_distro(XuiWidget *w)
{
    (void)w;
    header("Choose your distribution", "Repositories, drivers and desktops adapt to your pick.");
}

static void page_distro(void)
{
    XuiWidget *c = xui_custom(draw_distro, 1024, 768);
    (void)c;

    XuiWidget *list = xui_list();
    xui_set_pos(list, 60, 150);
    xui_set_size(list, 900, 300);
    JValue *r = rpc("distros", NULL);
    if (r && json_obj_get_bool(r, "ok", false)) {
        W.uefi = json_obj_get_bool(r, "uefi", false);
        W.is_vm = json_obj_get_bool(r, "isVm", true);
        JValue *ds = json_obj_get(r, "distros");
        if (ds) {
            for (size_t i = 0; i < ds->n; i++) {
                char row[256];
                snprintf(row, sizeof row, "%-8s — %s (%s)",
                         json_obj_get_str(ds->items[i], "id", "?"),
                         json_obj_get_str(ds->items[i], "name", "?"),
                         json_obj_get_str(ds->items[i], "engine", "?"));
                xui_list_add(list, row);
                /* preselect the current profile distro */
                const char *id = json_obj_get_str(ds->items[i], "id", "");
                if (str_ieq(id, W.profile.distro)) list->selected = (int)i;
            }
        }
    } else {
        xui_list_add(list, "debian   — Debian 13 (trixie) (offline fallback)");
        xui_list_add(list, "arch     — Arch Linux (rolling) (offline fallback)");
    }
    json_free(r);
    list->on_change = distro_pick;

    /* device preset picker (phase 3): Steam Deck / handhelds */
    XuiWidget *pl = xui_list();
    xui_set_pos(pl, 60, 480);
    xui_set_size(pl, 900, 120);
    xui_list_add(pl, "none     — keep my own choices");
    size_t npresets = 0;
    const DevicePreset *presets = catalog_presets(&npresets);
    for (size_t i = 0; i < npresets; i++) {
        char row[160];
        snprintf(row, sizeof row, "%-8s — %.100s", presets[i].id, presets[i].name);
        xui_list_add(pl, row);
    }
    pl->selected = 0;
    if (W.profile.device_preset[0]) {
        for (size_t i = 0; i < npresets; i++)
            if (str_ieq(presets[i].id, W.profile.device_preset))
                pl->selected = (int)i + 1;
    }
    pl->on_change = preset_pick;

    nav_row("Next", wiz_next_cb);
}

/* ================================================================ DESKTOP */

static void desktop_pick(XuiWidget *l, void *user)
{
    (void)user;
    if (l->selected < 0) return;
    char id[64];
    snprintf(id, sizeof id, "%s", l->rows[l->selected]);
    char *dash = strchr(id, ' ');
    if (dash) *dash = '\0';
    DesktopId d;
    if (desktop_from(id, &d)) W.profile.desktop = d;
}

static void page_desktop(void)
{
    XuiWidget *hd = page_header();
    (void)hd;

    XuiWidget *list = xui_list();
    xui_set_pos(list, 60, 160);
    xui_set_size(list, 900, 420);
    char extra[64];
    snprintf(extra, sizeof extra, "\"distro\":\"%s\"", W.profile.distro);
    JValue *r = rpc("de_list", extra);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *ds = json_obj_get(r, "desktops");
        if (ds) {
            for (size_t i = 0; i < ds->n; i++) {
                char row[128];
                snprintf(row, sizeof row, "%-9s %s",
                         json_obj_get_str(ds->items[i], "id", "?"),
                         json_obj_get_str(ds->items[i], "name", "?"));
                xui_list_add(list, row);
                if (str_ieq(json_obj_get_str(ds->items[i], "id", ""),
                            desktop_str(W.profile.desktop)))
                    list->selected = (int)i;
            }
        }
    }
    json_free(r);
    list->on_change = desktop_pick;
    nav_row("Next", wiz_next_cb);
}

/* ================================================================ NVIDIA */

static void nv_pick(XuiWidget *w, void *user)
{
    (void)user;
    NvDriver d;
    if (nv_driver_from(w->text, &d)) {
        W.profile.nv_driver = d;
        if (d == NV_OPEN) W.profile.nv_modeset = true;
    }
}

static void nv_modeset_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.nv_modeset = w->on;
}

static void page_nvidia(void)
{
    XuiWidget *hd = page_header();
    (void)hd;

    char extra[64];
    snprintf(extra, sizeof extra, "\"distro\":\"%s\"", W.profile.distro);
    JValue *r = rpc("nv_choices", extra);
    int y = 160;
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *ch = json_obj_get(r, "choices");
        if (ch) {
            for (size_t i = 0; i < ch->n; i++) {
                const char *drv = json_obj_get_str(ch->items[i], "driver", "");
                bool rec = json_obj_get_bool(ch->items[i], "recommended", false);
                char label[256];
                snprintf(label, sizeof label, "%s%s", drv,
                         rec ? "   [RECOMMENDED]" : "");
                XuiWidget *w = xui_radio(label, 1,
                                         str_ieq(drv, nv_driver_str(W.profile.nv_driver)),
                                         nv_pick, NULL);
                xui_set_pos(w, 60, y);
                y += 26;
                /* cards line */
                char cards[256];
                snprintf(cards, sizeof cards, "      %s",
                        json_obj_get_str(ch->items[i], "cards", ""));
                XuiWidget *cd = xui_label_dim(cards);
                xui_set_pos(cd, 60, y);
                y += 22;
            }
        }
    } else {
        XuiWidget *none = xui_radio("none   no driver", 1, true, nv_pick, NULL);
        xui_set_pos(none, 60, y);
    }
    json_free(r);

    XuiWidget *ms = xui_check("Enable KMS/modeset (recommended; required for the open module)",
                              W.profile.nv_modeset, nv_modeset_toggle, NULL);
    xui_set_pos(ms, 60, y + 20);

    nav_row("Next", wiz_next_cb);
}

/* ================================================================ REPOS */

static void repo_toggle(XuiWidget *w, void *user)
{
    (void)user;
    /* the row text starts with the toggle id; reuse xui text fields */
    const char *t = w->text;
    if (str_starts_with(t, "nonfree"))      W.profile.repo_nonfree = w->on;
    else if (str_starts_with(t, "extras"))   W.profile.repo_extras  = w->on;
    else if (str_starts_with(t, "multilib")) W.profile.repo_multilib = w->on;
    else if (str_starts_with(t, "testing"))  W.profile.repo_testing  = w->on;
}

static void page_repos(void)
{
    XuiWidget *hd = page_header();
    (void)hd;
    XuiWidget *title = xui_label_dim("Enable the components you need:");
    xui_set_pos(title, 40, 126);

    char extra[64];
    snprintf(extra, sizeof extra, "\"distro\":\"%s\"", W.profile.distro);
    JValue *r = rpc("repos_for", extra);
    int y = 170;
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *rs = json_obj_get(r, "repos");
        if (rs) {
            for (size_t i = 0; i < rs->n; i++) {
                const char *id = json_obj_get_str(rs->items[i], "id", "");
                const char *name = json_obj_get_str(rs->items[i], "name", "");
                bool nvn = json_obj_get_bool(rs->items[i], "neededForNvidia", false);
                bool on = str_ieq(id, "nonfree") ? W.profile.repo_nonfree :
                          str_ieq(id, "extras")  ? W.profile.repo_extras  :
                          str_ieq(id, "multilib")? W.profile.repo_multilib :
                          str_ieq(id, "testing")  ? W.profile.repo_testing : false;
                char label[512];
                snprintf(label, sizeof label, "%s: %s%s", id, name,
                         nvn ? "   (i) NEEDED FOR NVIDIA DRIVERS" : "");
                XuiWidget *cb = xui_check(label, on, repo_toggle, NULL);
                xui_set_pos(cb, 60, y);
                y += 28;
                /* (i) description as dim text */
                const char *desc = json_obj_get_str(rs->items[i], "desc", "");
                XuiWidget *d = xui_label_wrap(desc, 880);
                xui_set_pos(d, 84, y);
                y += 20 + 20 * 2;    /* 2-3 wrapped lines */
            }
        }
    }
    json_free(r);
    nav_row("Next", wiz_next_cb);
}

/* ================================================================ ACCOUNT */

static void acct_user_changed(XuiWidget *w, void *user)
{
    (void)user;
    snprintf(W.profile.username, sizeof W.profile.username, "%s",
             xui_entry_text(w));
}

static void acct_full_changed(XuiWidget *w, void *user)
{
    (void)user;
    snprintf(W.profile.fullname, sizeof W.profile.fullname, "%s",
             xui_entry_text(w));
}

static void acct_host_changed(XuiWidget *w, void *user)
{
    (void)user;
    snprintf(W.profile.hostname, sizeof W.profile.hostname, "%s",
             xui_entry_text(w));
}

static XuiWidget *g_pw_entry, *g_pw2_entry;

static void acct_pw_changed(XuiWidget *w, void *user)
{
    (void)user;
    g_pw_entry = w;
}

static void acct_pw2_changed(XuiWidget *w, void *user)
{
    (void)user;
    g_pw2_entry = w;
}

/* hash the password through the daemon right before leaving the page so
 * plaintext never sits in the profile */
static bool acct_hash_password(void)
{
    if (!g_pw_entry) return false;
    const char *pw = xui_entry_text(g_pw_entry);
    const char *pw2 = g_pw2_entry ? xui_entry_text(g_pw2_entry) : pw;
    if (!pw || !*pw) {
        page_error_set("Enter a password.");
        return false;
    }
    if (strcmp(pw, pw2) != 0) {
        page_error_set("Passwords do not match.");
        return false;
    }
    char extra[512];
    char *esc = NULL;
    /* JSON-escape the password for the wire */
    {
        JValue *s = json_new_string(pw);
        esc = json_write(s, false);      /* yields "quoted-escaped" */
        json_free(s);
    }
    snprintf(extra, sizeof extra, "\"password\":%s", esc);
    free(esc);
    JValue *r = rpc("hash_password", extra);
    if (!r || !json_obj_get_bool(r, "ok", false)) {
        page_error_set(r ? json_obj_get_str(r, "error", "hash failed") : "daemon unreachable");
        json_free(r);
        return false;
    }
    snprintf(W.profile.password_hash, sizeof W.profile.password_hash,
             "%s", json_obj_get_str(r, "hash", ""));
    json_free(r);
    return true;
}

static void acct_root_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.set_root_password = w->on;
}

static void acct_ssh_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.ssh_enabled = w->on;
}

static void page_account(void)
{
    XuiWidget *hd = page_header();
    (void)hd;

    XuiWidget *l1 = xui_label("Username");
    xui_set_pos(l1, 60, 150);
    XuiWidget *e1 = xui_entry(W.profile.username, false);
    xui_set_pos(e1, 60, 172);
    xui_set_size(e1, 300, 30);
    e1->on_change = acct_user_changed;

    XuiWidget *l2 = xui_label("Full name (optional)");
    xui_set_pos(l2, 400, 150);
    XuiWidget *e2 = xui_entry(W.profile.fullname, false);
    xui_set_pos(e2, 400, 172);
    xui_set_size(e2, 300, 30);
    e2->on_change = acct_full_changed;

    XuiWidget *l3 = xui_label("Computer name");
    xui_set_pos(l3, 60, 230);
    XuiWidget *e3 = xui_entry(W.profile.hostname[0] ? W.profile.hostname : "lingua-host", false);
    xui_set_pos(e3, 60, 252);
    xui_set_size(e3, 300, 30);
    e3->on_change = acct_host_changed;

    XuiWidget *l4 = xui_label("Password");
    xui_set_pos(l4, 60, 310);
    XuiWidget *e4 = xui_entry("", true);
    xui_set_pos(e4, 60, 332);
    xui_set_size(e4, 300, 30);
    e4->on_change = acct_pw_changed;
    g_pw_entry = e4;

    XuiWidget *l5 = xui_label("Password (repeat)");
    xui_set_pos(l5, 400, 310);
    XuiWidget *e5 = xui_entry("", true);
    xui_set_pos(e5, 400, 332);
    xui_set_size(e5, 300, 30);
    e5->on_change = acct_pw2_changed;
    g_pw2_entry = e5;

    XuiWidget *root = xui_check("Set a root password too", W.profile.set_root_password,
                                acct_root_toggle, NULL);
    xui_set_pos(root, 60, 400);

    XuiWidget *ssh = xui_check("Enable the SSH server", W.profile.ssh_enabled,
                               acct_ssh_toggle, NULL);
    xui_set_pos(ssh, 60, 430);

    /* privilege escalation (phase 4) */
    XuiWidget *et = xui_label("Privilege escalation tool");
    xui_set_pos(et, 400, 395);
    XuiWidget *el = xui_list();
    xui_set_pos(el, 400, 415);
    xui_set_size(el, 300, 80);
    xui_list_add(el, "none — no sudo/doas (unprivileged user)");
    xui_list_add(el, "sudo — the classic, available everywhere");
    xui_list_add(el, "doas — small sudo replacement (opendoas)");
    el->selected = (int)W.profile.esc_tool;
    el->on_change = esc_tool_pick;

    int py = 505;
    if (W.profile.esc_tool != ESC_NONE) {
        XuiWidget *pr = xui_check("Make this user an administrator (wheel/sudo group)",
                                  W.profile.user_privileged, esc_priv_toggle, NULL);
        xui_set_pos(pr, 400, py); py += 28;
    }
    if (W.profile.esc_tool != ESC_NONE && W.profile.user_privileged) {
        XuiWidget *np = xui_check("Passwordless root for this user (DANGEROUS)",
                                  W.profile.esc_passwordless, esc_pwless_toggle, NULL);
        xui_set_pos(np, 400, py); py += 40;
        if (W.profile.esc_passwordless) {
            /* clear red warning right under the checkbox */
            XuiWidget *warn = xui_label("!! anyone with this account gets root with NO password — "
                                        "only do this on single-user systems");
            xui_set_pos(warn, 420, py - 6);
        }
    }

    nav_row("Next", wiz_next_cb);
}

/* ================================================================ STORAGE */

static void disk_pick(XuiWidget *l, void *user)
{
    (void)user;
    if (l->selected < 0) return;
    /* row: "/dev/vda  MODEL  40.0 GiB" — path is the first token */
    const char *row = l->rows[l->selected];
    size_t n = 0;
    while (row[n] && row[n] != ' ' && n + 1 < sizeof W.profile.target_disk)
        n++;
    memcpy(W.profile.target_disk, row, n);
    W.profile.target_disk[n] = '\0';
}

static void partmode_pick(XuiWidget *w, void *user)
{
    (void)user;
    if (str_starts_with(w->text, "guided")) W.profile.part_mode = PART_MODE_GUIDED;
    else if (str_starts_with(w->text, "semi"))  W.profile.part_mode = PART_MODE_SEMI;
    else if (str_starts_with(w->text, "manual")) W.profile.part_mode = PART_MODE_MANUAL;
}

static void swap_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.swap_enabled = w->on;
}

static void luks_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.encrypt = w->on;
    if (!w->on) {
        W.profile.luks_pass_set = false;
        memset(W.profile.luks_passphrase, 0, sizeof W.profile.luks_passphrase);
    }
    wiz_refresh();      /* show/hide the passphrase entries */
}

static void lvm_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.use_lvm = w->on;
    if (w->on) W.profile.btrfs_subvols = false;   /* mutually exclusive */
    wiz_refresh();
}

static void btrfs_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.btrfs_subvols = w->on;
    if (w->on) W.profile.use_lvm = false;
    wiz_refresh();
}

static void home_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.separate_home = w->on;
}

/* ---- privilege escalation (phase 4) ---- */
static void esc_tool_pick(XuiWidget *l, void *user)
{
    (void)user;
    if (l->selected < 0) return;
    /* rows: "none — ...", "sudo — ...", "doas — ..." */
    char buf[64];
    snprintf(buf, sizeof buf, "%s", l->rows[l->selected]);
    char *dash = strchr(buf, ' ');
    if (dash) *dash = '\0';
    if (str_ieq(buf, "sudo"))      W.profile.esc_tool = ESC_SUDO;
    else if (str_ieq(buf, "doas")) W.profile.esc_tool = ESC_DOAS;
    else                           W.profile.esc_tool = ESC_NONE;
    if (W.profile.esc_tool == ESC_NONE)
        W.profile.user_privileged = W.profile.esc_passwordless = false;
    wiz_refresh();
}

static void esc_priv_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.user_privileged = w->on;
    if (!w->on) W.profile.esc_passwordless = false;
    wiz_refresh();
}

static void esc_pwless_toggle(XuiWidget *w, void *user)
{
    (void)user;
    W.profile.esc_passwordless = w->on;
    wiz_refresh();
}

/* LUKS passphrase: validated when leaving the page; the PLAINTEXT is kept
 * only in WizardState and the entry widgets — never in an exported profile.
 * (profile_to_json never serializes it; the daemon gets it on install.) */
static void luks_pw_changed(XuiWidget *w, void *user) { (void)user; g_luks_pw = w; }
static void luks_pw2_changed(XuiWidget *w, void *user) { (void)user; g_luks_pw2 = w; }

static void page_storage(void)
{
    XuiWidget *hd = page_header();
    (void)hd;

    XuiWidget *t = xui_label("Target disk (this disk will be ERASED)");
    xui_set_pos(t, 40, 120);

    XuiWidget *list = xui_list();
    xui_set_pos(list, 60, 150);
    xui_set_size(list, 900, 220);
    JValue *r = rpc("disks_list", NULL);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *ds = json_obj_get(r, "disks");
        if (ds) {
            for (size_t i = 0; i < ds->n; i++) {
                char row[300];
                double gb = json_obj_get_num(ds->items[i], "sizeBytes", 0) /
                            (1024.0 * 1024.0 * 1024.0);
                snprintf(row, sizeof row, "%-10s  %6.1f GiB  %s%s",
                         json_obj_get_str(ds->items[i], "path", "?"),
                         gb,
                         json_obj_get_str(ds->items[i], "model", "?"),
                         json_obj_get_bool(ds->items[i], "isInstallerMedium", false)
                             ? "   [INSTALLER MEDIUM]" : "");
                xui_list_add(list, row);
            }
        }
    } else {
        xui_list_add(list, "(daemon unreachable — connect to linguad)");
    }
    json_free(r);
    list->on_change = disk_pick;

    int y = 400;
    XuiWidget *g = xui_radio("guided — erase and auto-partition", 2,
                             W.profile.part_mode == PART_MODE_GUIDED, partmode_pick, NULL);
    xui_set_pos(g, 60, y); y += 26;
    XuiWidget *s = xui_radio("semi — auto layout, sizes editable later", 2,
                             W.profile.part_mode == PART_MODE_SEMI, partmode_pick, NULL);
    xui_set_pos(s, 60, y); y += 26;
    XuiWidget *m = xui_radio("manual — full control (advanced)", 2,
                             W.profile.part_mode == PART_MODE_MANUAL, partmode_pick, NULL);
    xui_set_pos(m, 60, y); y += 40;

    XuiWidget *sw = xui_check("Create a swap partition", W.profile.swap_enabled,
                              swap_toggle, NULL);
    xui_set_pos(sw, 60, y); y += 30;

    /* storage stack (phase 3) */
    XuiWidget *enc = xui_check("Encrypt the disk (LUKS2 full-disk encryption)",
                               W.profile.encrypt, luks_toggle, NULL);
    xui_set_pos(enc, 60, y); y += 28;
    if (W.profile.encrypt) {
        XuiWidget *l1 = xui_label("Disk passphrase");
        xui_set_pos(l1, 84, y);
        g_luks_pw = xui_entry("", true);
        xui_set_pos(g_luks_pw, 250, y);
        xui_set_size(g_luks_pw, 240, 26);
        g_luks_pw->on_change = luks_pw_changed;
        XuiWidget *l2 = xui_label("Repeat");
        xui_set_pos(l2, 520, y);
        g_luks_pw2 = xui_entry("", true);
        xui_set_pos(g_luks_pw2, 610, y);
        xui_set_size(g_luks_pw2, 240, 26);
        g_luks_pw2->on_change = luks_pw2_changed;
        y += 36;
    }
    XuiWidget *lvm = xui_check("Use LVM (logical volumes inside the system partition)",
                               W.profile.use_lvm, lvm_toggle, NULL);
    xui_set_pos(lvm, 60, y); y += 28;
    XuiWidget *btr = xui_check("btrfs with subvolumes (@ @home @log @snapshots)",
                               W.profile.btrfs_subvols, btrfs_toggle, NULL);
    xui_set_pos(btr, 60, y); y += 28;
    XuiWidget *hms = xui_check("Separate /home", W.profile.separate_home,
                               home_toggle, NULL);
    xui_set_pos(hms, 60, y); y += 34;

    nav_row("Next", wiz_next_cb);
}

/* ================================================================ BOOT */

static void bl_pick(XuiWidget *w, void *user)
{
    (void)user;
    Bootloader b;
    if (bootloader_from(w->text, &b)) W.profile.bootloader = b;
}

static void page_boot(void)
{
    XuiWidget *hd = page_header();
    (void)hd;

    XuiWidget *t = xui_label(W.uefi
        ? "UEFI firmware — all four bootloaders are available"
        : "BIOS (MBR) — only GRUB and Limine (BIOS support is limited)");
    xui_set_pos(t, 40, 120);

    int y = 170;
    static const struct { Bootloader b; const char *label; } opts[] = {
        { BOOTLOADER_GRUB, "grub — GRUB (classic, everywhere)" },
        { BOOTLOADER_LIMINE, "limine — Limine (modern, fast)" },
        { BOOTLOADER_SYSTEMD_BOOT, "systemd-boot — UEFI only" },
        { BOOTLOADER_EFISTUB, "efistub — UEFI only, kernel directly on ESP" },
    };
    for (size_t i = 0; i < 4; i++) {
        bool offered = W.uefi || opts[i].b == BOOTLOADER_GRUB ||
                       opts[i].b == BOOTLOADER_LIMINE;
        if (!offered) continue;
        XuiWidget *rb = xui_radio(opts[i].label, 3,
                                  W.profile.bootloader == opts[i].b, bl_pick, NULL);
        xui_set_pos(rb, 60, y);
        y += 28;
    }

    nav_row("Next", wiz_next_cb);
}

/* ================================================================ SUMMARY */

static void draw_summary(XuiWidget *w)
{
    (void)w;
    header("Summary", "Everything below will be installed. Review carefully.");

    char buf[512];
    int y = 150;
    int row = 0;
    static const struct { const char *k; } items[] = {
        { "distro" }, { "desktop" }, { "nvidia" }, { "storage" }, { "boot" },
    };
    (void)items; (void)row;

    snprintf(buf, sizeof buf, "Distro:      %s %s", W.profile.distro, W.profile.release);
    xui_draw_text(60, y, buf, UI_FG, NULL); y += 24;
    snprintf(buf, sizeof buf, "Desktop:     %s (%s)", desktop_human(W.profile.desktop),
             W.profile.display_manager);
    xui_draw_text(60, y, buf, UI_FG, NULL); y += 24;
    snprintf(buf, sizeof buf, "NVIDIA:      %s%s", nv_driver_human(W.profile.nv_driver),
             W.profile.nv_modeset ? " — modeset on" : "");
    xui_draw_text(60, y, buf, UI_FG, NULL); y += 24;
    snprintf(buf, sizeof buf, "Privilege:   %s%s%s%s",
             esc_tool_str(W.profile.esc_tool),
             W.profile.user_privileged ? " (admin)" : "",
             W.profile.esc_passwordless ? " PASSWORDLESS" : "",
             W.profile.esc_tool != ESC_NONE && !W.profile.user_privileged
                 ? " (unprivileged)" : "");
    xui_draw_text(60, y, buf, UI_FG, NULL); y += 24;
    snprintf(buf, sizeof buf, "Disk:        %s (%s)%s%s%s", W.profile.target_disk,
             part_mode_str(W.profile.part_mode),
             W.profile.encrypt ? " LUKS" : "",
             W.profile.use_lvm ? " LVM" : "",
             W.profile.btrfs_subvols ? " btrfs-subvols" : "");
    xui_draw_text(60, y, buf, W.profile.target_disk[0] ? UI_FG : UI_ERR, NULL); y += 24;
    snprintf(buf, sizeof buf, "Bootloader:  %s (%s)", bootloader_str(W.profile.bootloader),
             W.uefi ? "UEFI" : "BIOS");
    xui_draw_text(60, y, buf, UI_FG, NULL); y += 24;
    snprintf(buf, sizeof buf, "User:        %s   Hostname: %s", W.profile.username,
             W.profile.hostname);
    xui_draw_text(60, y, buf, UI_FG, NULL); y += 24;
    snprintf(buf, sizeof buf, "Timezone:    %s (%s)", W.profile.timezone,
             W.profile.country_code[0] ? W.profile.country_code : "-");
    xui_draw_text(60, y, buf, UI_FG, NULL); y += 24;
    snprintf(buf, sizeof buf, "Repos:       nonfree=%d extras=%d multilib=%d testing=%d",
             W.profile.repo_nonfree, W.profile.repo_extras,
             W.profile.repo_multilib, W.profile.repo_testing);
    xui_draw_text(60, y, buf, UI_FG_DIM, NULL); y += 40;

    if (W.profile.target_disk[0]) {
        xui_draw_text(60, y, "WARNING: the target disk above will be erased.", UI_WARN, "b:");
    }
}

static void summary_install(XuiWidget *w, void *user)
{
    (void)w; (void)user;
    /* hash the account password through the daemon before sending */
    wiz_goto(PAGE_PROGRESS);
}

static void summary_save(XuiWidget *w, void *user)
{
    (void)w; (void)user;
    JValue *j = profile_to_json(&W.profile);
    char *text = json_write(j, true);
    json_free(j);
    write_file_atomic("lingua-profile.json", text, strlen(text));
    free(text);
    page_error_set("Profile saved to lingua-profile.json");
}

static void page_summary(void)
{
    XuiWidget *c = xui_custom(draw_summary, 1024, 768);
    (void)c;

    XuiWidget *save = xui_button("Save profile (.json)", summary_save, NULL);
    xui_set_pos(save, 1024 - 40 - 210, 768 - 56);
    xui_set_size(save, 200, 34);

    XuiWidget *go = xui_button("Install now", summary_install, NULL);
    xui_set_pos(go, 1024 - 40 - 130 - 210 - 10, 768 - 56);
    xui_set_size(go, 130, 34);

    XuiWidget *back = xui_button("Back", wiz_back_cb, NULL);
    xui_set_pos(back, 40, 768 - 56);
    xui_set_size(back, 100, 34);
}

/* ================================================================ PROGRESS */

static XuiWidget *g_prog;
static XuiWidget *g_prog_label;
static XuiWidget *g_loglist;
static bool g_install_started;
static bool g_install_done;

static void progress_install_start(void)
{
    if (g_install_started) return;
    g_install_started = true;

    /* build the profile JSON and hand it to the daemon */
    JValue *j = profile_to_json(&W.profile);
    JValue *rep = rpc_profile("install", j);
    json_free(j);
    bool ok = rep && json_obj_get_bool(rep, "ok", false);
    if (!ok)
        page_error_set(rep ? json_obj_get_str(rep, "error", "install refused") : "no reply");
    json_free(rep);
}

static void progress_tick(void);     /* forward */

static void draw_progress(XuiWidget *w)
{
    (void)w;
    header("Installing", "Downloading and installing — do not power off.");
    progress_tick();      /* poll daemon on every repaint while on this page */
}

static void progress_tick(void)
{
    if (!g_install_started || g_install_done) return;
    JValue *r = rpc("install_status", NULL);
    if (!r) return;
    const char *state = json_obj_get_str(r, "state", "idle");
    int step = (int)json_obj_get_num(r, "step", 0);
    int total = (int)json_obj_get_num(r, "total", 1);
    JValue *log = json_obj_get(r, "log");

    if (g_prog && total > 0)
        g_prog->progress = step * 1000 / total;
    if (g_loglist && log) {
        xui_list_clear(g_loglist);
        for (size_t i = 0; i < log->n; i++)
            xui_list_add(g_loglist, log->items[i]->string);
        g_loglist->scroll = log->n > 8 ? (int)log->n - 8 : 0;
    }
    if (str_ieq(state, "done") || str_ieq(state, "failed")) {
        g_install_done = true;
        if (g_prog_label) {
            if (str_ieq(state, "done"))
                xui_entry_set_text(g_prog_label, "Installation finished — reboot when ready.");
        }
        if (g_prog) g_prog->progress = str_ieq(state, "done") ? 1000 : g_prog->progress;
        if (str_ieq(state, "failed")) {
            const char *err = json_obj_get_str(r, "error", "?");
            page_error_set(err);
        }
    }
    json_free(r);
    xui_redraw();
}

static void progress_install_button(XuiWidget *w, void *user)
{
    (void)w; (void)user;
    progress_install_start();
}

static void page_progress(void)
{
    XuiWidget *c = xui_custom(draw_progress, 1024, 768);
    (void)c;
    g_prog = xui_progress();
    xui_set_pos(g_prog, 60, 140);
    xui_set_size(g_prog, 904, 22);
    g_loglist = xui_list();
    xui_set_pos(g_loglist, 60, 180);
    xui_set_size(g_loglist, 904, 420);
    g_prog_label = xui_entry("", false);   /* status line reuse */
    xui_widget_set_hidden(g_prog_label, true);

    XuiWidget *go = xui_button("Install", progress_install_button, NULL);
    xui_set_pos(go, 1024 - 40 - 130, 768 - 56);
    xui_set_size(go, 130, 34);
    if (g_install_started) xui_widget_set_hidden(go, true);
}

/* ================================================================ motion bridge */

/* xui doesn't know about the map widget's pointer needs; the wizard
 * forwards motion events through this hook installed at startup. */
static void on_motion_forward(int x, int y)
{
    wmap_notify_pointer(x, y);
}

/* xui calls this on MotionNotify via the global below */
void xui_set_motion_hook(void (*fn)(int, int));

/* ================================================================ main */

/* scripted smoke-test driver (env LINGUA_GUI_SCRIPT=<file>) */
static void smoke_step(void);
static bool g_smoke_mode;

int wizard_main(int argc, char **argv)
{
    (void)argc; (void)argv;

    profile_defaults(&W.profile, "debian");
    W.page = PAGE_WELCOME;
    W.is_vm = true;

    const char *sock = daemon_socket_default();
    if (daemon_connect(sock)) {
        JValue *r = rpc("ping", NULL);
        if (r && json_obj_get_bool(r, "ok", false))
            W.daemon_version = xstrdup(json_obj_get_str(r, "version", "?"));
        json_free(r);
        r = rpc("distros", NULL);
        if (r && json_obj_get_bool(r, "ok", false)) {
            W.uefi = json_obj_get_bool(r, "uefi", false);
            W.is_vm = json_obj_get_bool(r, "isVm", true);
        }
        json_free(r);
    } else {
        W.daemon_version = NULL;
    }

    extern int wizard_socket_fd(void);
    XuiApp app = { .extra_fd = wizard_socket_fd() };
    if (!xui_init(&app, 1024, 768, "Lingua Installer"))
        return 1;

    if (getenv("LINGUA_GUI_SCRIPT")) {
        g_smoke_mode = true;
        xui_test_hook_install(smoke_step);
    }
    xui_set_motion_hook(on_motion_forward);

    wiz_refresh();
    xui_run();

    daemon_disconnect();
    return 0;
}

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv)
{
    return wizard_main(argc, argv);
}

/* ------------------------------------------------------- smoke test driver */

#include <sys/time.h>

/* Reads simple commands from $LINGUA_GUI_SCRIPT, one per line:
 *   click <x> <y>          send a button press at window coords
 *   wait <ms>              sleep
 *   shot <name>             screenshot via ffmpeg in the shell driver
 *   quit                    exit the loop
 * The script steps through pages and captures each one; the shell wrapper
 * (scripts/gui-smoke.sh) runs ffmpeg at the right moments.
 */
static FILE *g_script_fp;
static int g_script_step_ms = 250;

static void smoke_step(void)
{
    static bool first = true;
    if (first) {
        const char *path = getenv("LINGUA_GUI_SCRIPT");
        if (!path) { xui_quit(); return; }
        g_script_fp = fopen(path, "r");
        if (!g_script_fp) { xui_quit(); return; }
        first = false;
    }
    char line[256];
    if (!fgets(line, sizeof line, g_script_fp)) {
        xui_quit();
        return;
    }
    str_trim(line);
    if (!line[0] || line[0] == '#') return;

    if (str_starts_with(line, "wait ")) {
        int ms = atoi(line + 5);
        usleep(ms * 1000);
    } else if (str_starts_with(line, "click ")) {
        int x = 0, y = 0;
        if (sscanf(line + 6, "%d %d", &x, &y) == 2) {
            Display *d = xui_display();
            Window root = DefaultRootWindow(d);
            XWarpPointer(d, None, root, 0, 0, 0, 0, x, y);
            XEvent ev = { 0 };
            ev.xbutton.type = ButtonPress;
            ev.xbutton.window = 0;   /* xui dispatches by coords */
            ev.xbutton.x = x;
            ev.xbutton.y = y;
            ev.xbutton.button = 1;
            ev.xbutton.same_screen = true;
            /* route through xui's own handler: synthesize on our window */
            Window w;
            int revert;
            XGetInputFocus(d, &w, &revert);
            (void)w;
            /* xui listens on its single window; send the event there */
            ev.xbutton.window = xui_win();
            ev.xbutton.root = root;
            XSendEvent(d, xui_win(), False, ButtonPressMask, &ev);
            XFlush(d);
            usleep(g_script_step_ms * 1000);
        }
    } else if (str_ieq(line, "type")) {
        /* not needed for the smoke path */
    } else if (str_ieq(line, "quit")) {
        xui_quit();
    }
    /* "shot" lines are handled by the shell wrapper via timing */
}

/* window id accessor declared in xui.h (implemented in xui.c) */
