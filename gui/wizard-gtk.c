/*
 * wizard-gtk.c — the Lingua wizard on GTK4 (phase 5).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Presentation only: every choice mutates WizCore (gui/wizard-core.c);
 * validation + page flow call back into the core. Reuses the toolkit-free
 * daemon client (gui/daemon.c). The X11 GUI stays the default until this
 * reaches page-for-page parity AND its smoke is green (docs/ROADMAP.md).
 *
 * Under plain Xvfb (CI) run with GSK_RENDERER=cairo — the GL renderers
 * cannot paint on Xvfb's GLX; on real hardware/Wayland the default
 * renderer works.
 */
#include "wizard-gtk.h"
#include "wizard.h"    /* daemon client API: rpc(), daemon_connect() */
#include "wizard-core.h"
#include "../backend/catalog.h"
#include "../common/json.h"
#include "../common/util.h"

#include <gtk/gtk.h>
#include <string.h>

/* keep the core's hash op wired to the daemon (no root needed: hash is
 * computed daemon-side in test mode too) */
static char *hash_via_daemon(const char *password)
{
    /* JSON-escape via the writer (same trick as the X11 wizard); rpc()
     * composes {"op":...,"id":N,<extra>} so extra is a BARE "key":value
     * pair — NOT an object (that was the bug: malformed JSON, parse
     * failed, hash came back NULL and the account page blocked) */
    JValue *s = json_new_string(password);
    char *esc = json_write(s, false);        /* "quoted-escaped" */
    json_free(s);
    char *extra = xasprintf("\"password\":%s", esc);
    free(esc);
    JValue *r = rpc("hash_password", extra);
    free(extra);
    if (!r || !json_obj_get_bool(r, "ok", false)) { json_free(r); return NULL; }
    char *hash = xstrdup(json_obj_get_str(r, "hash", ""));
    json_free(r);
    return hash;
}

/* ------------------------------------------------------------------ app */

static GtkWidget *g_window;
static GtkWidget *g_stack;          /* one child per page */
static GtkWidget *g_error_label;   /* validation error, bottom bar */
static GtkWidget *g_back_btn, *g_next_btn;
static GtkWidget *g_page_title;

/* per-page widget caches so values survive page switches */
typedef struct {
    /* storage page */
    GtkWidget *disk_list, *swap_chk, *enc_chk, *lukes_pw1, *luks_pw2,
              *lvm_chk, *btrfs_chk, *home_chk;
    /* account page */
    GtkWidget *user_e, *full_e, *host_e, *pw_e, *pw2_e, *root_chk,
              *ssh_chk, *esc_list, *priv_chk, *pwless_chk;
    /* distro page */
    GtkWidget *distro_list, *preset_list;
    /* desktop page */
    GtkWidget *de_list;
    /* nvidia page */
    GtkWidget *nv_list;
    /* repos page */
    GtkWidget *repos_box;
    /* boot page */
    GtkWidget *bl_list;
    /* network page */
    GtkWidget *net_label, *wifi_list;
    /* map page: country + zone combo (parity of function, not pixels) */
    GtkWidget *country_combo, *zone_combo;
} PageWidgets;
static PageWidgets PW;

static void rebuild_page(void);      /* fwd */

static void set_error(const char *msg)
{
    if (!msg) msg = "";
    gtk_label_set_text(GTK_LABEL(g_error_label), msg);
}

/* sync core inputs that live in widgets BEFORE wizcore_next() runs */
static void sync_inputs(void)
{
    switch (wizcore_page()) {
    case WC_PAGE_ACCOUNT: {
        const char *u = gtk_editable_get_text(GTK_EDITABLE(PW.user_e));
        if (u[0]) snprintf(WC.profile.username, sizeof WC.profile.username, "%s", u);
        /* empty entry text must NOT wipe a staged password (the smoke walk
         * seeds WC.in before widgets exist; also protects a page re-build
         * from clearing what the user typed before the rebuild) */
        const char *pw = PW.pw_e ? gtk_editable_get_text(GTK_EDITABLE(PW.pw_e)) : "";
        const char *pw2 = PW.pw2_e ? gtk_editable_get_text(GTK_EDITABLE(PW.pw2_e)) : "";
        if (pw[0]) snprintf(WC.in.password, sizeof WC.in.password, "%s", pw);
        if (pw2[0]) snprintf(WC.in.password2, sizeof WC.in.password2, "%s", pw2);
        WC.in.set_root_password = gtk_check_button_get_active(GTK_CHECK_BUTTON(PW.root_chk));
        WC.profile.ssh_enabled = gtk_check_button_get_active(GTK_CHECK_BUTTON(PW.ssh_chk));
        const char *h = PW.host_e ? gtk_editable_get_text(GTK_EDITABLE(PW.host_e)) : "";
        if (h[0]) snprintf(WC.profile.hostname, sizeof WC.profile.hostname, "%s", h);
        break;
    }
    case WC_PAGE_STORAGE:
        snprintf(WC.in.luks_pass, sizeof WC.in.luks_pass, "%s",
                 PW.lukes_pw1 ? gtk_editable_get_text(GTK_EDITABLE(PW.lukes_pw1)) : "");
        snprintf(WC.in.luks_pass2, sizeof WC.in.luks_pass2, "%s",
                 PW.luks_pw2 ? gtk_editable_get_text(GTK_EDITABLE(PW.luks_pw2)) : "");
        break;
    default:
        break;
    }
}

static void on_next(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    sync_inputs();
    char *err = wizcore_next();
    if (err) {
        set_error(err);
        free(err);
        return;
    }
    set_error("");
    rebuild_page();
}

static void on_back(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    wizcore_back();
    set_error("");
    rebuild_page();
}

/* ---------------------------------------------------------------- pages */

static void page_welcome(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Welcome to Lingua");
    gtk_widget_add_css_class(t, "title-1");
    gtk_box_append(GTK_BOX(box), t);
    GtkWidget *info = gtk_label_new(NULL);
    char txt[512];
    snprintf(txt, sizeof txt,
             "One ISO. Every distro.\n"
             "Installer %s — kernel %s live ISO\n"
             "Backend: %s\n"
             "Firmware: %s   Environment: %s\n"
             "Network-only installs; VM-only guard active.",
             LINGUA_VERSION, LINGUA_KERNEL_VER,
             WC.daemon_version[0] ? WC.daemon_version : "NOT connected",
             WC.uefi ? "UEFI" : "BIOS (MBR)",
             WC.is_vm ? "virtual machine" : "physical hardware");
    gtk_label_set_text(GTK_LABEL(info), txt);
    gtk_widget_add_css_class(info, "dim-label");
    gtk_box_append(GTK_BOX(box), info);
}

static void page_network(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Network");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);

    PW.net_label = gtk_label_new(WC.online ? "Online (network install possible)"
                                           : "Checking network...");
    gtk_box_append(GTK_BOX(box), PW.net_label);

    PW.wifi_list = gtk_list_box_new();
    JValue *r = rpc("wifi_scan", NULL);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *nets = json_obj_get(r, "nets");
        if (nets && nets->n > 0) {
            for (size_t i = 0; i < nets->n; i++) {
                char row[160];
                snprintf(row, sizeof row, "%-28s %d dBm  %s",
                         json_obj_get_str(nets->items[i], "ssid", "?"),
                         (int)json_obj_get_num(nets->items[i], "signalDbm", 0),
                         json_obj_get_bool(nets->items[i], "open", false)
                             ? "open" : "secured");
                gtk_list_box_insert(GTK_LIST_BOX(PW.wifi_list),
                                    gtk_label_new(row), -1);
            }
        } else {
            gtk_list_box_insert(GTK_LIST_BOX(PW.wifi_list),
                                gtk_label_new("(no wireless networks — ethernet is fine)"), -1);
        }
    } else {
        gtk_list_box_insert(GTK_LIST_BOX(PW.wifi_list),
                            gtk_label_new("(no wireless interface or daemon unreachable)"), -1);
    }
    json_free(r);
    gtk_widget_set_hexpand(PW.wifi_list, true);
    gtk_box_append(GTK_BOX(box), PW.wifi_list);
}

static void on_country_activated(GtkListBox *l, GtkListBoxRow *row, gpointer u)
{
    (void)l; (void)u;
    gint idx = gtk_list_box_row_get_index(row);
    JValue *r = rpc("countries", NULL);
    if (!r) return;
    JValue *cs = json_obj_get(r, "countries");
    if (!cs || (guint)idx >= cs->n) { json_free(r); return; }
    snprintf(WC.profile.country_code, sizeof WC.profile.country_code, "%s",
             json_obj_get_str(cs->items[idx], "code", ""));
    json_free(r);

    char extra[64];
    snprintf(extra, sizeof extra, "{\"country\":\"%s\"}", WC.profile.country_code);
    JValue *z = rpc("zones_for", extra);
    if (!z) return;
    JValue *zs = json_obj_get(z, "zones");
    if (zs) {
        GtkWidget *zl = gtk_list_box_new();
        for (size_t i = 0; i < zs->n; i++) {
            JValue *item = zs->items[i];
            if (item && item->type == JV_STRING) {
                GtkWidget *lbl = gtk_label_new(item->string);
                gtk_widget_set_halign(lbl, GTK_ALIGN_START);
                gtk_list_box_insert(GTK_LIST_BOX(zl), lbl, -1);
            }
        }
        gtk_widget_set_name(zl, "zones");
        GtkWidget *holder = g_object_get_data(G_OBJECT(l), "holder");
        if (holder) gtk_box_append(GTK_BOX(holder), zl);
    }
    json_free(z);
}

static void page_map(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Where are you?");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);
    GtkWidget *hint = gtk_label_new("Pick your country — the timezone list follows.");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(box), hint);

    GtkWidget *holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    g_object_set_data(G_OBJECT(holder), "holder", holder);
    gtk_box_append(GTK_BOX(box), holder);

    GtkWidget *cl = gtk_list_box_new();
    g_object_set_data(G_OBJECT(cl), "holder", holder);
    g_signal_connect(cl, "row-activated", G_CALLBACK(on_country_activated), NULL);
    gtk_widget_set_hexpand(cl, true);
    gtk_box_append(GTK_BOX(holder), cl);

    JValue *r = rpc("countries", NULL);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *cs = json_obj_get(r, "countries");
        if (cs)
            for (size_t i = 0; i < cs->n; i++) {
                char label[160];
                snprintf(label, sizeof label, "%s (%s)",
                         json_obj_get_str(cs->items[i], "name", "?"),
                         json_obj_get_str(cs->items[i], "code", ""));
                GtkWidget *lbl = gtk_label_new(label);
                gtk_widget_set_halign(lbl, GTK_ALIGN_START);
                gtk_list_box_insert(GTK_LIST_BOX(cl), lbl, -1);
            }
    }
    json_free(r);
}

static void on_distro_activated(GtkListBox *l, GtkListBoxRow *row, gpointer u)
{
    (void)u;
    guint idx = gtk_list_box_row_get_index(row);
    JValue *r = rpc("distros", NULL);
    if (!r) return;
    JValue *ds = json_obj_get(r, "distros");
    if (!ds || idx >= ds->n) { json_free(r); return; }
    const char *id = json_obj_get_str(ds->items[idx], "id", "");
    profile_defaults(&WC.profile, id);
    if (WC.profile.device_preset[0]) {
        char saved[32];
        snprintf(saved, sizeof saved, "%s", WC.profile.device_preset);
        profile_apply_preset(&WC.profile, saved, NULL);
    }
    json_free(r);
}

static void on_preset_activated(GtkListBox *l, GtkListBoxRow *row, gpointer u)
{
    (void)u;
    guint idx = gtk_list_box_row_get_index(row);
    if (idx == 0) {
        WC.profile.device_preset[0] = '\0';
        WC.profile.handheld_scaling = false;
        return;
    }
    size_t n = 0;
    const DevicePreset *ps = catalog_presets(&n);
    if (idx - 1 < n) {
        if (profile_apply_preset(&WC.profile, ps[idx - 1].id, NULL))
            snprintf(WC.profile.device_preset, sizeof WC.profile.device_preset,
                     "%s", ps[idx - 1].id);
    }
}

static void page_distro(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Choose your distribution");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);

    PW.distro_list = gtk_list_box_new();
    JValue *r = rpc("distros", NULL);
    if (r) {
        WC.uefi = json_obj_get_bool(r, "uefi", false);
        WC.is_vm = json_obj_get_bool(r, "isVm", true);
        JValue *ds = json_obj_get(r, "distros");
        if (ds) {
            for (size_t i = 0; i < ds->n; i++) {
                char row[256];
                snprintf(row, sizeof row, "%-8s — %s (%s)",
                         json_obj_get_str(ds->items[i], "id", "?"),
                         json_obj_get_str(ds->items[i], "name", "?"),
                         json_obj_get_str(ds->items[i], "engine", "?"));
                GtkWidget *lbl = gtk_label_new(row);
                gtk_widget_set_halign(lbl, GTK_ALIGN_START);
                gtk_list_box_insert(GTK_LIST_BOX(PW.distro_list), lbl, -1);
            }
        }
    }
    json_free(r);
    g_signal_connect(PW.distro_list, "row-activated",
                     G_CALLBACK(on_distro_activated), NULL);
    gtk_widget_set_hexpand(PW.distro_list, true);
    gtk_box_append(GTK_BOX(box), PW.distro_list);

    GtkWidget *pt = gtk_label_new("Device preset (optional)");
    gtk_widget_add_css_class(pt, "dim-label");
    gtk_box_append(GTK_BOX(box), pt);
    PW.preset_list = gtk_list_box_new();
    gtk_list_box_insert(GTK_LIST_BOX(PW.preset_list),
                        gtk_label_new("none     — keep my own choices"), -1);
    size_t n = 0;
    const DevicePreset *ps = catalog_presets(&n);
    for (size_t i = 0; i < n; i++) {
        char row[160];
        snprintf(row, sizeof row, "%-8s — %s", ps[i].id, ps[i].name);
        gtk_list_box_insert(GTK_LIST_BOX(PW.preset_list), gtk_label_new(row), -1);
    }
    g_signal_connect(PW.preset_list, "row-activated",
                     G_CALLBACK(on_preset_activated), NULL);
    gtk_widget_set_hexpand(PW.preset_list, true);
    gtk_box_append(GTK_BOX(box), PW.preset_list);
}

static void page_desktop(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Desktop environment");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);

    PW.de_list = gtk_list_box_new();
    char extra[64];
    snprintf(extra, sizeof extra, "{\"distro\":\"%s\"}", WC.profile.distro);
    JValue *r = rpc("de_list", extra);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *ds = json_obj_get(r, "desktops");
        if (ds)
            for (size_t i = 0; i < ds->n; i++) {
                char row[128];
                snprintf(row, sizeof row, "%-10s %s (dm: %s)",
                         json_obj_get_str(ds->items[i], "id", "?"),
                         json_obj_get_str(ds->items[i], "name", "?"),
                         json_obj_get_str(ds->items[i], "displayManager", "?"));
                GtkWidget *lbl = gtk_label_new(row);
                gtk_widget_set_halign(lbl, GTK_ALIGN_START);
                gtk_list_box_insert(GTK_LIST_BOX(PW.de_list), lbl, -1);
            }
    }
    json_free(r);
    gtk_widget_set_hexpand(PW.de_list, true);
    gtk_box_append(GTK_BOX(box), PW.de_list);
}

static void page_nvidia(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("NVIDIA driver");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);
    GtkWidget *hint = gtk_label_new("Leave on 'none' unless you have an NVIDIA GPU.");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(box), hint);

    PW.nv_list = gtk_list_box_new();
    char extra[64];
    snprintf(extra, sizeof extra, "{\"distro\":\"%s\"}", WC.profile.distro);
    JValue *r = rpc("nv_choices", extra);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *cs = json_obj_get(r, "choices");
        if (cs)
            for (size_t i = 0; i < cs->n; i++) {
                char row[256];
                snprintf(row, sizeof row, "%-12s %s [%s]",
                         json_obj_get_str(cs->items[i], "driver", "?"),
                         json_obj_get_str(cs->items[i], "summary", ""),
                         json_obj_get_str(cs->items[i], "cards", ""));
                GtkWidget *lbl = gtk_label_new(row);
                gtk_widget_set_halign(lbl, GTK_ALIGN_START);
                gtk_list_box_insert(GTK_LIST_BOX(PW.nv_list), lbl, -1);
            }
    }
    json_free(r);
    gtk_widget_set_hexpand(PW.nv_list, true);
    gtk_box_append(GTK_BOX(box), PW.nv_list);
}

static void page_repos(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Repositories");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);

    PW.repos_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    char extra[64];
    snprintf(extra, sizeof extra, "{\"distro\":\"%s\"}", WC.profile.distro);
    JValue *r = rpc("repos_for", extra);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *rs = json_obj_get(r, "repos");
        if (rs)
            for (size_t i = 0; i < rs->n; i++) {
                char label[220];
                snprintf(label, sizeof label, "%s%s%s",
                         json_obj_get_str(rs->items[i], "name", "?"),
                         json_obj_get_bool(rs->items[i], "neededForNvidia", false)
                             ? "  (needed for NVIDIA)" : "",
                         json_obj_get_bool(rs->items[i], "defaultOn", false)
                             ? "  [default on]" : "");
                GtkWidget *chk = gtk_check_button_new_with_label(label);
                const char *id = json_obj_get_str(rs->items[i], "id", "");
                bool on = str_ieq(id, "nonfree") ? WC.profile.repo_nonfree :
                          str_ieq(id, "extras")  ? WC.profile.repo_extras  :
                          str_ieq(id, "multilib") ? WC.profile.repo_multilib :
                          WC.profile.repo_testing;
                gtk_check_button_set_active(GTK_CHECK_BUTTON(chk), on);
                gtk_box_append(GTK_BOX(PW.repos_box), chk);
            }
    }
    json_free(r);
    gtk_box_append(GTK_BOX(box), PW.repos_box);
}

static void on_esc_activated(GtkListBox *l, GtkListBoxRow *row, gpointer u)
{
    (void)l; (void)u;
    gint idx = gtk_list_box_row_get_index(row);
    WC.profile.esc_tool = (idx == 1) ? ESC_SUDO : (idx == 2) ? ESC_DOAS : ESC_NONE;
    if (WC.profile.esc_tool == ESC_NONE)
        WC.profile.user_privileged = WC.profile.esc_passwordless = false;
    rebuild_page();
}

static void page_account(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Your account");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_box_append(GTK_BOX(box), grid);

    struct { const char *label; GtkWidget **entry; bool secret; int x, y; } fields[] = {
        { "Username",       &PW.user_e,  false, 0, 0 },
        { "Full name",      &PW.full_e,  false, 1, 0 },
        { "Computer name",  &PW.host_e,  false, 0, 1 },
        { "Password",       &PW.pw_e,    true,  0, 2 },
        { "Password (repeat)", &PW.pw2_e, true, 1, 2 },
    };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new(fields[i].label),
                        fields[i].x * 2, fields[i].y, 1, 1);
        *fields[i].entry = gtk_entry_new();
        gtk_entry_set_visibility(GTK_ENTRY(*fields[i].entry), !fields[i].secret);
        gtk_editable_set_text(GTK_EDITABLE(*fields[i].entry),
            fields[i].entry == &PW.user_e ? WC.profile.username :
            fields[i].entry == &PW.full_e  ? WC.profile.fullname  :
            fields[i].entry == &PW.host_e  ? WC.profile.hostname  : "");
        gtk_grid_attach(GTK_GRID(grid), *fields[i].entry,
                        fields[i].x * 2 + 1, fields[i].y, 1, 1);
    }

    PW.root_chk = gtk_check_button_new_with_label("Set a root password too");
    PW.ssh_chk = gtk_check_button_new_with_label("Enable the SSH server");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.ssh_chk), WC.profile.ssh_enabled);
    gtk_box_append(GTK_BOX(box), PW.root_chk);
    gtk_box_append(GTK_BOX(box), PW.ssh_chk);

    /* privilege escalation (phase 4) */
    GtkWidget *esc_label = gtk_label_new("Privilege escalation tool");
    gtk_widget_add_css_class(esc_label, "dim-label");
    gtk_box_append(GTK_BOX(box), esc_label);
    PW.esc_list = gtk_list_box_new();
    gtk_list_box_insert(GTK_LIST_BOX(PW.esc_list),
                        gtk_label_new("none — no sudo/doas (unprivileged user)"), -1);
    gtk_list_box_insert(GTK_LIST_BOX(PW.esc_list),
                        gtk_label_new("sudo — the classic, available everywhere"), -1);
    gtk_list_box_insert(GTK_LIST_BOX(PW.esc_list),
                        gtk_label_new("doas — small sudo replacement (opendoas)"), -1);
    g_signal_connect(PW.esc_list, "row-activated", G_CALLBACK(on_esc_activated), NULL);
    gtk_box_append(GTK_BOX(box), PW.esc_list);

    if (WC.profile.esc_tool != ESC_NONE) {
        PW.priv_chk = gtk_check_button_new_with_label(
            "Make this user an administrator (wheel/sudo group)");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.priv_chk),
                                    WC.profile.user_privileged);
        gtk_box_append(GTK_BOX(box), PW.priv_chk);
        if (WC.profile.user_privileged) {
            PW.pwless_chk = gtk_check_button_new_with_label(
                "Passwordless root for this user (DANGEROUS)");
            gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.pwless_chk),
                                        WC.profile.esc_passwordless);
            gtk_box_append(GTK_BOX(box), PW.pwless_chk);
            if (WC.profile.esc_passwordless) {
                GtkWidget *warn = gtk_label_new(
                    "!! anyone with this account gets root with NO password — "
                    "only do this on single-user systems");
                gtk_widget_add_css_class(warn, "error");
                gtk_box_append(GTK_BOX(box), warn);
            }
        }
    }
}

static void on_disk_activated(GtkListBox *l, GtkListBoxRow *row, gpointer u)
{
    (void)l; (void)u;
    gint idx = gtk_list_box_row_get_index(row);
    JValue *r = rpc("disks_list", NULL);
    if (!r) return;
    JValue *ds = json_obj_get(r, "disks");
    if (!ds || (guint)idx >= ds->n) { json_free(r); return; }
    snprintf(WC.profile.target_disk, sizeof WC.profile.target_disk, "%s",
             json_obj_get_str(ds->items[idx], "path", ""));
    json_free(r);
}

static void page_storage(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Storage");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);
    GtkWidget *hint = gtk_label_new("Target disk (this disk will be ERASED)");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(box), hint);

    PW.disk_list = gtk_list_box_new();
    JValue *r = rpc("disks_list", NULL);
    if (r && json_obj_get_bool(r, "ok", false)) {
        JValue *ds = json_obj_get(r, "disks");
        if (ds)
            for (size_t i = 0; i < ds->n; i++) {
                char row[300];
                double gb = json_obj_get_num(ds->items[i], "sizeBytes", 0) /
                            (1024.0 * 1024.0 * 1024.0);
                snprintf(row, sizeof row, "%-10s  %6.1f GiB  %s%s",
                         json_obj_get_str(ds->items[i], "path", "?"), gb,
                         json_obj_get_str(ds->items[i], "model", "?"),
                         json_obj_get_bool(ds->items[i], "isInstallerMedium", false)
                             ? "   [INSTALLER MEDIUM]" : "");
                GtkWidget *lbl = gtk_label_new(row);
                gtk_widget_set_halign(lbl, GTK_ALIGN_START);
                gtk_list_box_insert(GTK_LIST_BOX(PW.disk_list), lbl, -1);
            }
    }
    json_free(r);
    g_signal_connect(PW.disk_list, "row-activated", G_CALLBACK(on_disk_activated), NULL);
    gtk_widget_set_hexpand(PW.disk_list, true);
    gtk_box_append(GTK_BOX(box), PW.disk_list);

    PW.swap_chk = gtk_check_button_new_with_label("Create a swap partition");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.swap_chk), WC.profile.swap_enabled);
    gtk_box_append(GTK_BOX(box), PW.swap_chk);

    PW.enc_chk = gtk_check_button_new_with_label(
        "Encrypt the disk (LUKS2 full-disk encryption)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.enc_chk), WC.profile.encrypt);
    gtk_box_append(GTK_BOX(box), PW.enc_chk);

    if (WC.profile.encrypt) {
        GtkWidget *grid = gtk_grid_new();
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Disk passphrase"), 0, 0, 1, 1);
        PW.lukes_pw1 = gtk_entry_new();
        gtk_entry_set_visibility(GTK_ENTRY(PW.lukes_pw1), false);
        gtk_grid_attach(GTK_GRID(grid), PW.lukes_pw1, 1, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Repeat"), 0, 1, 1, 1);
        PW.luks_pw2 = gtk_entry_new();
        gtk_entry_set_visibility(GTK_ENTRY(PW.luks_pw2), false);
        gtk_grid_attach(GTK_GRID(grid), PW.luks_pw2, 1, 1, 1, 1);
        gtk_box_append(GTK_BOX(box), grid);
    }

    PW.lvm_chk = gtk_check_button_new_with_label(
        "Use LVM (logical volumes inside the system partition)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.lvm_chk), WC.profile.use_lvm);
    gtk_box_append(GTK_BOX(box), PW.lvm_chk);

    PW.btrfs_chk = gtk_check_button_new_with_label(
        "btrfs with subvolumes (@ @home @log @snapshots)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.btrfs_chk), WC.profile.btrfs_subvols);
    gtk_box_append(GTK_BOX(box), PW.btrfs_chk);

    PW.home_chk = gtk_check_button_new_with_label("Separate /home");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(PW.home_chk), WC.profile.separate_home);
    gtk_box_append(GTK_BOX(box), PW.home_chk);
}

static void page_boot(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Bootloader");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);
    GtkWidget *hint = gtk_label_new(WC.uefi
        ? "UEFI: GRUB, Limine, systemd-boot or EFISTUB"
        : "BIOS: GRUB or Limine");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(box), hint);

    PW.bl_list = gtk_list_box_new();
    static const char *uefi_bls[] = { "grub", "limine", "systemd-boot", "efistub" };
    static const char *bios_bls[] = { "grub", "limine" };
    const char **bls = WC.uefi ? uefi_bls : bios_bls;
    int n = WC.uefi ? 4 : 2;
    for (int i = 0; i < n; i++)
        gtk_list_box_insert(GTK_LIST_BOX(PW.bl_list), gtk_label_new(bls[i]), -1);
    gtk_box_append(GTK_BOX(box), PW.bl_list);
}

static void page_summary(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Ready to install");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);

    char buf[1024];
    snprintf(buf, sizeof buf,
        "Distro:      %s (%s)\n"
        "Desktop:     %s (%s)\n"
        "Kernel:      %s\n"
        "Locale:      %s  Timezone: %s\n"
        "User:        %s%s\n"
        "Privilege:   %s%s%s%s\n"
        "Disk:        %s (%s)%s%s%s\n"
        "Swap:        %s\n"
        "Bootloader:  %s\n"
        "Hostname:    %s",
        WC.profile.distro, WC.profile.release,
        desktop_str(WC.profile.desktop), WC.profile.display_manager,
        WC.profile.kernel,
        WC.profile.locale, WC.profile.timezone,
        WC.profile.username,
        WC.profile.autologin ? " (autologin)" : "",
        esc_tool_str(WC.profile.esc_tool),
        WC.profile.user_privileged ? " (admin)" : "",
        WC.profile.esc_passwordless ? " PASSWORDLESS" : "",
        WC.profile.esc_tool != ESC_NONE && !WC.profile.user_privileged
            ? " (unprivileged)" : "",
        WC.profile.target_disk, part_mode_str(WC.profile.part_mode),
        WC.profile.encrypt ? " LUKS" : "",
        WC.profile.use_lvm ? " LVM" : "",
        WC.profile.btrfs_subvols ? " btrfs-subvols" : "",
        WC.profile.swap_enabled ? "yes" : "no",
        bootloader_str(WC.profile.bootloader),
        WC.profile.hostname);
    GtkWidget *s = gtk_label_new(buf);
    gtk_widget_set_halign(s, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), s);
}

static void page_progress(GtkWidget *box)
{
    GtkWidget *t = gtk_label_new("Installing...");
    gtk_widget_add_css_class(t, "title-2");
    gtk_box_append(GTK_BOX(box), t);
    GtkWidget *hint = gtk_label_new(
        "The root backend runs the install; progress streams from linguad.");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(box), hint);
}

/* -------------------------------------------------------------- rebuild */

static void (*page_builders[WC_PAGE_COUNT])(GtkWidget *) = {
    [WC_PAGE_WELCOME]  = page_welcome,
    [WC_PAGE_NETWORK]  = page_network,
    [WC_PAGE_MAP]      = page_map,
    [WC_PAGE_DISTRO]   = page_distro,
    [WC_PAGE_DESKTOP]  = page_desktop,
    [WC_PAGE_NVIDIA]   = page_nvidia,
    [WC_PAGE_REPOS]    = page_repos,
    [WC_PAGE_ACCOUNT]  = page_account,
    [WC_PAGE_STORAGE]   = page_storage,
    [WC_PAGE_BOOT]     = page_boot,
    [WC_PAGE_SUMMARY]  = page_summary,
    [WC_PAGE_PROGRESS] = page_progress,
};

static const char *page_titles[WC_PAGE_COUNT] = {
    "Welcome", "Network", "Location", "Distro", "Desktop", "NVIDIA",
    "Repositories", "Account", "Storage", "Boot", "Summary", "Install",
};

static void rebuild_page(void)
{
    /* wipe + rebuild the stack child for the current page */
    GtkWidget *child = gtk_stack_get_child_by_name(GTK_STACK(g_stack), "page");
    if (child) gtk_stack_remove(GTK_STACK(g_stack), child);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_widget_set_margin_top(box, 24);
    gtk_widget_set_margin_bottom(box, 24);
    gtk_widget_set_margin_start(box, 32);
    gtk_widget_set_margin_end(box, 32);
    page_builders[wizcore_page()](box);
    gtk_stack_add_named(GTK_STACK(g_stack), box, "page");
    gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "page");

    gtk_label_set_text(GTK_LABEL(g_page_title), page_titles[wizcore_page()]);
    gtk_widget_set_visible(g_back_btn, wizcore_back_allowed());
    gtk_button_set_label(GTK_BUTTON(g_next_btn),
                         wizcore_page() == WC_PAGE_SUMMARY ? "Install" :
                         wizcore_page() == WC_PAGE_PROGRESS ? "Done" : "Next");
}

/* ---------------------------------------------------------- smoke mode
 * GTK filters synthetic XSendEvents, so the external click driver cannot
 * drive this GUI. Instead LINGUA_GTK_SMOKE=<file> runs a scripted walk:
 * lines "next", "back", "goto N", "shot PATH" (ffmpeg x11grab like the
 * x11 smoke), "quit". Same capture pipeline, same PIL checks, no root.
 */
static void smoke_run(void)
{
    const char *path = getenv("LINGUA_GTK_SMOKE");
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "lingua-gui-gtk: cannot open smoke script\n"); return; }
    /* seed a valid profile so page validation lets the walk continue:
     * username + password via the hash op, a target disk from the daemon */
    snprintf(WC.profile.username, sizeof WC.profile.username, "alice");
    snprintf(WC.in.password, sizeof WC.in.password, "hunter2hunter2");
    snprintf(WC.in.password2, sizeof WC.in.password2, "hunter2hunter2");
    {
        JValue *r = rpc("disks_list", NULL);
        if (r) {
            JValue *ds = json_obj_get(r, "disks");
            /* first disk that is NOT the installer medium */
            if (ds)
                for (size_t i = 0; i < ds->n; i++) {
                    if (!json_obj_get_bool(ds->items[i], "isInstallerMedium", false)) {
                        snprintf(WC.profile.target_disk, sizeof WC.profile.target_disk,
                                 "%s", json_obj_get_str(ds->items[i], "path", ""));
                        break;
                    }
                }
            json_free(r);
        }
    }
    if (!f) { fprintf(stderr, "lingua-gui-gtk: cannot open smoke script\n"); return; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        str_trim(line);
        if (!line[0] || line[0] == '#') continue;
        if (str_ieq(line, "next"))      on_next(NULL, NULL);
        else if (str_ieq(line, "back")) on_back(NULL, NULL);
        else if (str_starts_with(line, "goto ")) {
            wizcore_goto(atoi(line + 5));
            rebuild_page();      /* the page change must re-render */
        }
        else if (str_starts_with(line, "shot ")) {
            /* cairo-on-Xvfb defers the actual blit; force the frame out:
             * request a redraw, pump until quiet, flush, sleep, pump, flush */
            if (g_window) gtk_widget_queue_draw(g_window);
            for (int i = 0; i < 200 && g_main_context_pending(NULL); i++)
                g_main_context_iteration(NULL, FALSE);
            for (int i = 0; i < 60; i++) g_main_context_iteration(NULL, FALSE);
            if (gdk_display_get_default()) {
                gdk_display_flush(gdk_display_get_default());
                g_usleep(250000);
                for (int i = 0; i < 60; i++) g_main_context_iteration(NULL, FALSE);
                gdk_display_flush(gdk_display_get_default());
                g_usleep(150000);
                gdk_display_flush(gdk_display_get_default());
            }
            char cmd[512];
            snprintf(cmd, sizeof cmd,
                     "ffmpeg -y -loglevel error -f x11grab -video_size 1024x768 "
                     "-i :99 -frames:v 1 %s", line + 5);
            /* the script is CI-controlled, never user input */
            if (system(cmd) != 0) fprintf(stderr, "shot failed: %s\n", line + 5);
        } else if (str_ieq(line, "quit")) break;
        /* let GTK paint the rebuilt page; never block (no X events under
         * bare Xvfb — g_main_context_iteration(NULL, TRUE) would hang) */
        for (int i = 0; i < 40; i++) g_main_context_iteration(NULL, FALSE);
        while (g_main_context_pending(NULL))
            g_main_context_iteration(NULL, FALSE);
    }
    fclose(f);
}

int wizard_gtk_main(int argc, char **argv)
{
    gtk_init();
    wizcore_init();
    wizcore_hash_fn = hash_via_daemon;

    /* connect the backend (test socket allowed like the X11 GUI) */
    daemon_connect(daemon_socket_default());
    JValue *r = rpc("ping", NULL);
    if (r) {
        snprintf(WC.daemon_version, sizeof WC.daemon_version, "%s",
                 json_obj_get_str(r, "version", "?"));
        json_free(r);
    }
    r = rpc("distros", NULL);
    if (r) {
        WC.uefi = json_obj_get_bool(r, "uefi", false);
        WC.is_vm = json_obj_get_bool(r, "isVm", true);
        json_free(r);
    }

    g_window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(g_window), "Lingua Installer");
    gtk_window_set_default_size(GTK_WINDOW(g_window), 1024, 768);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(g_window), root);

    /* header: title + page name */
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_top(header, 10);
    gtk_widget_set_margin_start(header, 16);
    gtk_widget_set_margin_end(header, 16);
    GtkWidget *logo = gtk_label_new("Lingua");
    gtk_widget_add_css_class(logo, "title-2");
    g_page_title = gtk_label_new("");
    gtk_widget_add_css_class(g_page_title, "dim-label");
    gtk_box_append(GTK_BOX(header), logo);
    gtk_box_append(GTK_BOX(header), g_page_title);
    gtk_box_append(GTK_BOX(root), header);

    g_stack = gtk_stack_new();
    gtk_widget_set_vexpand(g_stack, true);
    gtk_box_append(GTK_BOX(root), g_stack);

    /* bottom bar: error + back/next */
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_top(bar, 6);
    gtk_widget_set_margin_bottom(bar, 10);
    gtk_widget_set_margin_start(bar, 16);
    gtk_widget_set_margin_end(bar, 16);
    g_error_label = gtk_label_new("");
    gtk_widget_add_css_class(g_error_label, "error");
    gtk_widget_set_hexpand(g_error_label, true);
    g_back_btn = gtk_button_new_with_label("Back");
    g_next_btn = gtk_button_new_with_label("Next");
    g_signal_connect(g_back_btn, "clicked", G_CALLBACK(on_back), NULL);
    g_signal_connect(g_next_btn, "clicked", G_CALLBACK(on_next), NULL);
    gtk_box_append(GTK_BOX(bar), g_error_label);
    gtk_box_append(GTK_BOX(bar), g_back_btn);
    gtk_box_append(GTK_BOX(bar), g_next_btn);
    gtk_box_append(GTK_BOX(root), bar);

    rebuild_page();
    gtk_window_present(GTK_WINDOW(g_window));
    /* paint once */
    for (int i = 0; i < 30; i++) g_main_context_iteration(NULL, FALSE);
    if (getenv("LINGUA_GTK_SMOKE")) smoke_run();
    while (1) g_main_context_iteration(NULL, TRUE);
    return 0;
}
