/*
 * net.h — WiFi autoscan + login + connectivity (network installs only).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINGUA_NET_H
#define LINGUA_NET_H

#include "../common/lingua.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char     ssid[64];
    int      signal_dbm;      /* -30 (great) .. -90 (unusable) */
    bool     open;           /* no password */
    char     security[24];   /* "WPA2-PSK-CCMP", "WPA3-SAE", "open", ... */
} WifiNet;

typedef struct {
    WifiNet nets[LINGUA_MAX_WIFI];
    size_t  n;
} WifiList;

/* Enumerate wifi interfaces (phy-backed, excludes loopback/ethernet). */
bool net_wifi_interfaces(char ifaces[][64], size_t *n);

/* Autoscan.  Brings the first interface up if needed, scans, parses
 * `iw dev <if> scan`.  Returns false when no wifi hardware present. */
bool net_wifi_scan(WifiList *out, char *err_detail, size_t err_len);

/* Connect to a network.  password==NULL for open networks.
 * Generates a wpa_supplicant config in /run, starts wpa_supplicant on the
 * interface, waits for association + DHCP (dhcpcd or systemd-networkd). */
bool net_wifi_connect(const char *ssid, const char *password, bool hidden, char **err);

/* Quick link state: is any interface carrying a global address? */
bool net_online(void);

/* Bring up ethernet (DHCP on all ether interfaces) — used at installer start. */
bool net_eth_up(char **err);

#endif
