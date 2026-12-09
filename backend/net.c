/*
 * net.c — WiFi autoscan + login + connectivity.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Design: the installer ALWAYS installs from the network (never from local
 * packages), so network bring-up is the first thing the backend does:
 *   1. ethernet present?  dhcpcd/networkd gets a lease automatically.
 *   2. no ethernet / user wants wifi?  autoscan and let the user log in.
 */
#include "net.h"
#include "lingua.h"
#include "log.h"
#include "proc.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

/* ------------------------------------------------------------ interfaces */

bool net_wifi_interfaces(char ifaces[][64], size_t *n)
{
    *n = 0;
    DIR *d = opendir("/sys/class/net");
    if (!d) return false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && *n < 8) {
        if (e->d_name[0] == '.') continue;
        char *p = xasprintf("/sys/class/net/%s/phy80211", e->d_name);
        if (is_dir(p)) {
            snprintf(ifaces[*n], 64, "%.63s", e->d_name);
            (*n)++;
        }
        free(p);
    }
    closedir(d);
    return *n > 0;
}

/* ------------------------------------------------------------ scan */

static int parse_signal(const char *line)
{
    /* "signal: -52.00 dBm" */
    const char *p = strchr(line, ':');
    if (!p) return -100;
    return (int)strtod(p + 1, NULL);
}

static void classify_security(const char *blob, char *out, size_t len, bool *open)
{
    *open = true;
    if (strstr(blob, "SAE"))        { snprintf(out, len, "WPA3");            *open = false; }
    else if (strstr(blob, "WPA2"))  { snprintf(out, len, "WPA2");            *open = false; }
    else if (strstr(blob, "WPA"))   { snprintf(out, len, "WPA");             *open = false; }
    else if (strstr(blob, "WEP"))   { snprintf(out, len, "WEP");             *open = false; }
    else                              snprintf(out, len, "open");
}

/* dedupe/add helper for the parser above */
void net_wifi_add(WifiList *l, const char *ssid, int sig, const char *sec_blob);

bool net_wifi_scan(WifiList *out, char *err_detail, size_t err_len)
{
    memset(out, 0, sizeof *out);
    char ifaces[8][64];
    size_t nif = 0;
    if (!net_wifi_interfaces(ifaces, &nif)) {
        snprintf(err_detail, err_len, "no wireless interface found");
        return false;
    }

    const char *ifc = ifaces[0];    /* phase 1: first wifi interface */

    /* bring up if needed */
    Argv up;
    argv_init(&up, "ip", "link", "set", ifc, "up", NULL);
    run_argv(up.v, NULL);
    argv_free(&up);

    /* trigger scan (fails with EBUSY while another scan runs — retry) */
    Argv scan;
    argv_init(&scan, "iw", "dev", ifc, "scan", NULL);
    char *raw = NULL;
    for (int attempt = 0; attempt < 3; attempt++) {
        int rc = run_argv(scan.v, &raw);
        if (rc == 0 && raw) break;
        free(raw); raw = NULL;
        usleep(500 * 1000);
    }
    argv_free(&scan);
    if (!raw) {
        snprintf(err_detail, err_len, "scan failed on %s (interface busy?)", ifc);
        return false;
    }

    /* parse BSS blocks */
    char *save = NULL;
    char *tok = strtok_r(raw, "\n", &save);
    char cur_ssid[64] = "";
    int cur_sig = -100;
    char cur_sec[256] = "";
    bool have = false;

    while (tok) {
        if (strncmp(tok, "BSS ", 4) == 0) {
            if (have && cur_ssid[0])
                net_wifi_add(out, cur_ssid, cur_sig, cur_sec);
            cur_ssid[0] = '\0'; cur_sig = -100; cur_sec[0] = '\0'; have = true;
        } else if (strncmp(tok, "\tSSID: ", 7) == 0) {
            char *v = str_trim(tok + 6);
            snprintf(cur_ssid, sizeof cur_ssid, "%s", v);
        } else if (strncmp(tok, "\tsignal:", 8) == 0) {
            cur_sig = parse_signal(tok);
        } else if (strncmp(tok, "\tRSN:", 5) == 0 ||
                   strncmp(tok, "\tWPA:", 5) == 0 ||
                   strncmp(tok, "\tAuthentication suites:", 22) == 0) {
            size_t room = sizeof cur_sec - strlen(cur_sec) - 2;
            strncat(cur_sec, tok, room);
            strcat(cur_sec, ";");
        }
        tok = strtok_r(NULL, "\n", &save);
    }
    if (have && cur_ssid[0])
        net_wifi_add(out, cur_ssid, cur_sig, cur_sec);
    free(raw);

    /* sort by signal, strongest first */
    for (size_t i = 0; i + 1 < out->n; i++) {
        for (size_t j = i + 1; j < out->n; j++) {
            if (out->nets[j].signal_dbm > out->nets[i].signal_dbm) {
                WifiNet t = out->nets[i];
                out->nets[i] = out->nets[j];
                out->nets[j] = t;
            }
        }
    }
    return out->n > 0;
}

/* dedupe/add helper for the parser above */
void net_wifi_add(WifiList *l, const char *ssid, int sig, const char *sec_blob)
{
    if (l->n >= LINGUA_MAX_WIFI) return;
    /* dedupe: keep strongest */
    for (size_t i = 0; i < l->n; i++) {
        if (strcmp(l->nets[i].ssid, ssid) == 0) {
            if (sig > l->nets[i].signal_dbm) l->nets[i].signal_dbm = sig;
            return;
        }
    }
    WifiNet *w = &l->nets[l->n++];
    snprintf(w->ssid, sizeof w->ssid, "%s", ssid);
    w->signal_dbm = sig;
    bool open;
    classify_security(sec_blob, w->security, sizeof w->security, &open);
    w->open = open;
}

/* ------------------------------------------------------------ connect */

bool net_wifi_connect(const char *ssid, const char *password, bool hidden, char **err)
{
    char ifaces[8][64];
    size_t nif = 0;
    if (!net_wifi_interfaces(ifaces, &nif)) {
        *err = xasprintf("no wireless interface");
        return false;
    }
    const char *ifc = ifaces[0];

    LOG_STEP("Connecting to Wi-Fi network '%s'", ssid);

    /* write wpa_supplicant.conf — psk written by root, file chmod 600.
     * Password never logged. */
    const char *tmpl =
        "ctrl_interface=/run/wpa_supplicant\n"
        "update_config=1\n"
        "network={\n"
        "  ssid=\"%s\"\n"
        "%s%s"
        "  scan_ssid=%d\n"
        "}\n";
    char pskline[512] = "";
    if (password && *password) {
        /* escape " and \ for the quoted string */
        char esc[256] = "";
        size_t j = 0;
        for (const char *p = password; *p && j < sizeof esc - 2; p++) {
            if (*p == '"' || *p == '\\') esc[j++] = '\\';
            esc[j++] = *p;
        }
        esc[j] = '\0';
        snprintf(pskline, sizeof pskline, "  psk=\"%s\"\n", esc);
    }
    char *conf = xasprintf(tmpl, ssid, pskline, "", hidden ? 1 : 0);
    const char *conf_path = "/run/lingua-wpa.conf";
    write_file_atomic(conf_path, conf, strlen(conf));
    chmod(conf_path, 0600);
    /* wipe the plaintext from the heap buffer we control */
    memset(conf, 0, strlen(conf));
    free(conf);
    memset(pskline, 0, sizeof pskline);

    Argv kill = {0};
    argv_init(&kill, "pkill", "wpa_supplicant", NULL);
    run_argv(kill.v, NULL);
    argv_free(&kill);
    usleep(300 * 1000);

    Argv wpa;
    argv_init(&wpa, "wpa_supplicant", "-B", "-i", ifc, "-c", conf_path, NULL);
    char *werr = NULL;
    int rc = run_argv(wpa.v, &werr);
    argv_free(&wpa);
    if (rc != 0) {
        *err = xasprintf("wpa_supplicant failed: %s", werr ? str_trim(werr) : "unknown");
        free(werr);
        return false;
    }
    free(werr);

    /* DHCP */
    Argv dhcp;
    if (path_exists("/usr/sbin/dhcpcd")) {
        argv_init(&dhcp, "dhcpcd", "-b", ifc, NULL);
    } else {
        argv_init(&dhcp, "systemd-run", "--quiet", "--wait", "systemd-networkd",
                  NULL);
        /* fall back: many live environments already run networkd */
        argv_free(&dhcp);
        argv_init(&dhcp, "networkctl", "reconfigure", ifc, NULL);
    }
    rc = run_argv(dhcp.v, NULL);
    argv_free(&dhcp);

    /* wait for a global address (up to 20s) */
    for (int i = 0; i < 20; i++) {
        if (net_online()) {
            unlink(conf_path);
            return true;
        }
        usleep(1000 * 1000);
    }
    unlink(conf_path);
    *err = xasprintf("associated but no IP address (DHCP timeout)");
    return false;
}

/* ------------------------------------------------------------ state */

bool net_online(void)
{
    char *out = run_capture((char *[]){ "ip", "-j", "-4", "addr", "show", NULL });
    if (!out) return false;
    bool ok = strstr(out, "\"scope\":\"global\"") != NULL;
    free(out);
    return ok;
}

bool net_eth_up(char **err)
{
    /* if we already have a global address, nothing to do */
    if (net_online()) return true;

    DIR *d = opendir("/sys/class/net");
    if (!d) { *err = xasprintf("cannot enumerate interfaces"); return false; }
    struct dirent *e;
    char ifc[64] = "";
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char *p = xasprintf("/sys/class/net/%s/phy80211", e->d_name);
        bool is_wifi = is_dir(p);
        free(p);
        if (is_wifi || str_ieq(e->d_name, "lo")) continue;
        char *type = xasprintf("/sys/class/net/%s/type", e->d_name);
        char *t = read_file_all(type, NULL);
        free(type);
        /* type 1 = ether */
        bool ether = t && str_trim(t)[0] == '1';
        free(t);
        if (ether) { snprintf(ifc, sizeof ifc, "%.63s", e->d_name); break; }
    }
    closedir(d);
    if (!ifc[0]) { *err = xasprintf("no ethernet interface"); return false; }

    Argv a;
    argv_init(&a, "ip", "link", "set", ifc, "up", NULL);
    run_argv(a.v, NULL);
    argv_free(&a);

    if (path_exists("/usr/sbin/dhcpcd")) {
        argv_init(&a, "dhcpcd", "-b", "-t", "20", ifc, NULL);
    } else {
        argv_init(&a, "networkctl", "reconfigure", ifc, NULL);
    }
    run_argv(a.v, NULL);
    argv_free(&a);

    for (int i = 0; i < 25; i++) {
        if (net_online()) return true;
        usleep(1000 * 1000);
    }
    *err = xasprintf("no DHCP lease on %s", ifc);
    return false;
}
