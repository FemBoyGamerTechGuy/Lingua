/*
 * main.c — lingua: the CLI installer (advanced users).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Modes:
 *   lingua                     interactive wizard (advanced users)
 *   lingua apply profile.json  unattended install from a saved profile
 *   lingua export [file]       dump current choices as a JSON profile
 *   lingua dryrun profile.json show the plan without touching anything
 *   lingua client              connect to a running linguad as the GUI does
 */
#include "../../common/ipc.h"
#include "../../common/json.h"
#include "../../common/lingua.h"
#include "../../common/log.h"
#include "../../common/proc.h"
#include "../../common/sysinfo.h"
#include "../../common/util.h"
#include "../backend/bootloader.h"
#include "../backend/catalog.h"
#include "../backend/disks.h"
#include "../backend/engines/engines.h"
#include "../backend/install.h"
#include "../backend/locale.h"
#include "../backend/mirrors.h"
#include "../backend/net.h"
#include "../common/profile.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <termios.h>
#include <unistd.h>

/* ------------------------------------------------------------- io helpers */

static char *ask(const char *prompt, const char *dflt)
{
    printf("%s", prompt);
    if (dflt) printf(" [%s] ", dflt);
    else printf(" ");
    fflush(stdout);
    size_t cap = 128, len = 0;
    char *buf = xmalloc(cap);
    int ch;
    while ((ch = getchar()) != '\n' && ch != EOF) {
        if (len + 1 >= cap) { cap *= 2; buf = xrealloc(buf, cap); }
        buf[len++] = (char)ch;
    }
    buf[len] = '\0';
    if (len == 0 && dflt) snprintf(buf, cap, "%s", dflt);
    return buf;
}

static char *ask_secret(const char *prompt)
{
    /* no-echo password entry */
    printf("%s", prompt);
    fflush(stdout);
    struct termios oldt = {0};
    struct termios not = {0};
    tcgetattr(STDIN_FILENO, &oldt);
    not = oldt;
    not.c_lflag &= ~ECHO;
    tcsetattr(STDIN_FILENO, TCSANOW, &not);
    size_t cap = 128, len = 0;
    char *buf = xmalloc(cap);
    int ch;
    while ((ch = getchar()) != '\n' && ch != EOF) {
        if (len + 1 >= cap) { cap *= 2; buf = xrealloc(buf, cap); }
        buf[len++] = (char)ch;
    }
    buf[len] = '\0';
    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
    printf("\n");
    return buf;
}

static int ask_index(const char *title, const char *const *opts, int n, int dflt)
{
    printf("%s\n", title);
    for (int i = 0; i < n; i++) printf("  %2d) %s\n", i + 1, opts[i]);
    char *s = ask("Choice:", xasprintf("%d", dflt));
    int v = atoi(s);
    free(s);
    if (v < 1 || v > n) return dflt;
    return v;
}

static bool ask_yesno(const char *q, bool dflt)
{
    char *s = ask(q, dflt ? "yes" : "no");
    bool yes = str_ieq(s, "y") || str_ieq(s, "yes");
    free(s);
    return yes;
}

static void banner(void)
{
    printf("\n"
           "  ╔══════════════════════════════════════════════════╗\n"
           "  ║   Lingua %s — %s            ║\n"
           "  ║   One ISO. Every distro.                         ║\n"
           "  ╚══════════════════════════════════════════════════╝\n"
           "  CLI wizard for advanced users (GUI comes in phase 2)\n\n",
           LINGUA_VERSION, LINGUA_TAGLINE);
}

/* ------------------------------------------------------------- wizard */

static int cmd_wizard(void)
{
    banner();

    /* 0. VM guard — bail out on bare metal before asking anything else */
    char *why = NULL;
    VmGuardResult vm = vm_guard_check(&why);
    if (vm == VMGUARD_BARE_METAL) {
        fprintf(stderr,
                "\n  REFUSING TO RUN: this machine does not look like a VM.\n"
                "  Lingua phase 1 is VM-only (safety). Reason: %s\n"
                "  Develop on QEMU/KVM only. Override: LINGUA_UNSAFE=1 (danger!)\n\n",
                why ? why : "?");
        return LINGUA_EXIT_REFUSED_VM;
    }
    printf("  [ok] VM detected: %s\n\n", why ? why : "?");
    free(why);

    /* 1. network */
    if (!net_online()) {
        char *nerr = NULL;
        if (!net_eth_up(&nerr)) {
            printf("  Ethernet not available (%s)\n", nerr ? nerr : "?");
            free(nerr);
        }
    }
    if (!net_online()) {
        printf("  No wired network — scanning Wi-Fi...\n");
        WifiList wl;
        char detail[256] = "";
        if (net_wifi_scan(&wl, detail, sizeof detail)) {
            printf("  %-32s %-8s %s\n", "SSID", "SIGNAL", "SECURITY");
            for (size_t i = 0; i < wl.n; i++)
                printf("  %2zu) %-29s %4d dBm  %s\n", i + 1,
                       wl.nets[i].ssid, wl.nets[i].signal_dbm, wl.nets[i].security);
            char *sel = ask("Network number (0 = skip):", "1");
            int idx = atoi(sel);
            free(sel);
            if (idx >= 1 && (size_t)idx <= wl.n) {
                char *pass = NULL;
                if (!wl.nets[idx - 1].open)
                    pass = ask_secret("Wi-Fi password: ");
                char *werr = NULL;
                if (!net_wifi_connect(wl.nets[idx - 1].ssid, pass, false, &werr)) {
                    fprintf(stderr, "  Wi-Fi failed: %s\n", werr ? werr : "?");
                    free(werr);
                    free(pass);
                    return LINGUA_EXIT_FAILED;
                }
                free(pass);
                printf("  [ok] connected\n");
            }
        } else {
            printf("  no Wi-Fi networks found: %s\n", detail);
        }
    }
    if (!sys_has_internet()) {
        fprintf(stderr, "\n  Lingua installs strictly from the network.\n"
                        "  No internet — aborting.\n");
        return LINGUA_EXIT_FAILED;
    }
    printf("  [ok] internet\n\n");

    /* 2. distro */
    size_t nd = 0;
    const DistroInfo **all = catalog_all(&nd);
    printf("  Which distro do you want to install?\n");
    for (size_t i = 0; i < nd; i++)
        printf("  %2zu) %-12s %s\n", i + 1, all[i]->id, all[i]->name);
    char *ds = ask("Distro number:", "1");
    size_t di = (size_t)atoi(ds) - 1;
    free(ds);
    if (di >= nd) di = 0;
    const DistroInfo *distro = all[di];

    LinguaProfile p;
    profile_defaults(&p, distro->id);

    /* release */
    {
        int n = 0;
        while (n < 4 && distro->releases[n]) n++;
        if (n > 1) {
            printf("  Release:\n");
            for (int i = 0; i < n; i++)
                printf("   %d) %s\n", i + 1, distro->releases[i]);
            char *rs = ask("Release number:", "1");
            int r = atoi(rs) - 1;
            free(rs);
            if (r >= 0 && r < n) snprintf(p.release, sizeof p.release, "%s", distro->releases[r]);
        } else {
            snprintf(p.release, sizeof p.release, "%s", distro->releases[0] ? distro->releases[0] : "rolling");
        }
    }

    /* 3. locale + country map */
    CountryList cl;
    if (countries_load(&cl, LINGUA_ISO3166_PATH)) {
        printf("  Select your country (map pick in the GUI; first 20 shown)\n");
        for (size_t i = 0; i < cl.n && i < 20; i++)
            printf("   %2zu) %s (%s)\n", i + 1, cl.countries[i].name, cl.countries[i].code);
        char *cs = ask("Country number (enter for full list):", "");
        if (cs && *cs) {
            size_t idx = (size_t)atoi(cs) - 1;
            if (idx < cl.n && idx < 20) {
                snprintf(p.country_code, sizeof p.country_code, "%s", cl.countries[idx].code);
                const char *tz = zone_default_for_country(p.country_code, LINGUA_ZONE1970_PATH);
                snprintf(p.timezone, sizeof p.timezone, "%s", tz);
            } else if (atoi(cs) > 0) {
                /* full list */
                for (size_t i = 0; i < cl.n; i++)
                    printf("   %3zu) %s (%s)\n", i + 1, cl.countries[i].name, cl.countries[i].code);
                char *cs2 = ask("Country number:", "1");
                size_t i2 = (size_t)atoi(cs2) - 1;
                free(cs2);
                if (i2 < cl.n) {
                    snprintf(p.country_code, sizeof p.country_code, "%s", cl.countries[i2].code);
                    const char *tz = zone_default_for_country(p.country_code, LINGUA_ZONE1970_PATH);
                    snprintf(p.timezone, sizeof p.timezone, "%s", tz);
                }
            }
        }
        free(cs);
        printf("  Timezone: %s\n", p.timezone);
    }
    char *tzin = ask("Timezone (enter = default):", p.timezone);
    if (tzin && *tzin && !str_ieq(tzin, p.timezone)) {
        if (zone_is_valid(tzin)) snprintf(p.timezone, sizeof p.timezone, "%s", tzin);
        else printf("  (unknown zone, keeping %s)\n", p.timezone);
    }
    free(tzin);

    char *loc = ask("Locale:", p.locale);
    if (loc && *loc) snprintf(p.locale, sizeof p.locale, "%s", loc);
    free(loc);

    /* 4. account */
    printf("\n  --- Account ---\n");
    char *uname = ask("Username:", "user");
    snprintf(p.username, sizeof p.username, "%s", uname);
    free(uname);
    char *fname = ask("Full name:", "");
    snprintf(p.fullname, sizeof p.fullname, "%s", fname);
    free(fname);
    char *pw1 = ask_secret("Password: ");
    char *pw2 = ask_secret("Password (again): ");
    if (!pw1 || !pw2 || strcmp(pw1, pw2) != 0 || !*pw1) {
        fprintf(stderr, "  passwords do not match\n");
        free(pw1); free(pw2);
        return LINGUA_EXIT_FAILED;
    }
    char *hash = password_hash(pw1);
    memset(pw1, 0, strlen(pw1));
    snprintf(p.password_hash, sizeof p.password_hash, "%s", hash);
    free(hash);
    free(pw1); free(pw2);
    p.set_root_password = ask_yesno("Set a root password too? (y/N)", false);
    if (p.set_root_password) {
        char *rp = ask_secret("Root password: ");
        char *rhash = password_hash(rp);
        free(rp);
        snprintf(p.root_password_hash, sizeof p.root_password_hash, "%s", rhash);
        free(rhash);
    }
    char *hn = ask("Hostname:", "lingua-host");
    snprintf(p.hostname, sizeof p.hostname, "%s", hn);
    free(hn);

    /* 5. disk + partitioning */
    printf("\n  --- Storage ---\n");
    DiskList dl;
    disks_scan(&dl);
    printf("  Disks:\n");
    for (size_t i = 0; i < dl.n; i++) {
        char *h = size_human(dl.disks[i].size_bytes);
        printf("   %2zu) %-10s %-24s %s%s\n", i + 1, dl.disks[i].path,
               dl.disks[i].model, h,
               dl.disks[i].is_installer_medium ? "  [INSTALLER MEDIUM]" : "");
        free(h);
    }
    char *dsk = ask("Target disk number:", "1");
    size_t dix = (size_t)atoi(dsk) - 1;
    free(dsk);
    if (dix >= dl.n) {
        fprintf(stderr, "  invalid disk\n");
        return LINGUA_EXIT_FAILED;
    }
    snprintf(p.target_disk, sizeof p.target_disk, "%s", dl.disks[dix].path);
    if (dl.disks[dix].is_installer_medium) {
        fprintf(stderr, "  refusing: that is the installer's own medium\n");
        return LINGUA_EXIT_REFUSED_DANGER;
    }

    const char *modes[] = { "Guided (erase disk, auto layout)",
                           "Semi-guided (edit sizes before apply)",
                           "Manual (full sfdisk-level control)" };
    int m = ask_index("Partitioning mode:", modes, 3, 1);
    p.part_mode = (PartMode)(m - 1);
    p.swap_enabled = ask_yesno("Create swap? (Y/n)", true);
    if (p.swap_enabled) {
        char *sw = ask("Swap size in MiB:", "4096");
        p.swap_mib = strtoull(sw, NULL, 10);
        free(sw);
    }

    /* storage stack (phase 3) */
    p.encrypt = ask_yesno("Encrypt the disk with LUKS2? (y/N)", false);
    if (p.encrypt) {
        char *lp1 = ask_secret("Disk passphrase: ");
        char *lp2 = ask_secret("Disk passphrase (again): ");
        if (!lp1 || !lp2 || !*lp1 || strcmp(lp1, lp2) != 0) {
            fprintf(stderr, "  passphrases do not match\n");
            free(lp1); free(lp2);
            return LINGUA_EXIT_FAILED;
        }
        snprintf(p.luks_passphrase, sizeof p.luks_passphrase, "%s", lp1);
        p.luks_pass_set = true;
        memset(lp1, 0, strlen(lp1));
        free(lp1); free(lp2);
    }
    p.use_lvm = ask_yesno("Use LVM? (y/N)", false);
    if (!p.use_lvm)
        p.btrfs_subvols = ask_yesno("btrfs with subvolumes (@ @home @log @snapshots)? (y/N)", false);
    p.separate_home = ask_yesno("Separate /home partition? (y/N)", false);

    /* device preset — distro aware (phase 3): may switch the distro */
    {
        size_t np = 0;
        const DevicePreset *pr = catalog_presets(&np);
        printf("\n  Device preset:\n");
        printf("   0) none — keep my own choices\n");
        for (size_t i = 0; i < np; i++)
            printf("   %zu) %-14s %s\n", i + 1, pr[i].name, pr[i].desc);
        char *ps = ask("Preset number:", "0");
        size_t pick = (size_t)atoi(ps);
        free(ps);
        if (pick >= 1 && pick <= np) {
            char *perr = NULL;
            if (profile_apply_preset(&p, pr[pick - 1].id, &perr)) {
                snprintf(p.device_preset, sizeof p.device_preset, "%.31s",
                         pr[pick - 1].id);
                printf("  preset %s applied (distro now: %s)\n",
                       pr[pick - 1].id, p.distro);
            } else {
                printf("  preset failed: %s\n", perr ? perr : "?");
                free(perr);
            }
        }
    }

    /* mirror choice — distro aware (phase 3) */
    if (ask_yesno("Pick a mirror by speed test? (y/N)", false)) {
        MirrorRanking rk;
        char *merr = NULL;
        printf("  probing mirrors...\n");
        if (mirrors_speed_test(distro->id, p.arch, &rk, &merr)) {
            for (size_t i = 0; i < rk.n; i++)
                printf("   %2zu) %-55s %8.1f ms\n", i + 1, rk.items[i].url,
                       rk.items[i].latency_ms);
            char *mi = ask("Mirror number (0 = default):", "0");
            size_t m = (size_t)atoi(mi);
            free(mi);
            if (m >= 1 && m <= rk.n)
                snprintf(p.mirror, sizeof p.mirror, "%s", rk.items[m - 1].url);
        } else {
            printf("  mirror probe failed (%s) — keeping default\n", merr ? merr : "?");
            free(merr);
        }
    }

    /* 6. repos — distro aware */
    printf("\n  --- Repositories (%s) ---\n", distro->id);
    size_t nr = 0;
    const RepoToggle *rt = catalog_repos_for(distro->id, &nr);
    for (size_t i = 0; i < nr; i++) {
        printf("  %s\n", rt[i].name);
        if (rt[i].needed_for_nvidia) printf("    ^ needed for NVIDIA drivers\n");
        bool on = ask_yesno("    Enable? ", rt[i].default_on);
        if (str_ieq(rt[i].id, "nonfree")) p.repo_nonfree = on;
        else if (str_ieq(rt[i].id, "extras")) p.repo_extras = on;
        else if (str_ieq(rt[i].id, "multilib")) p.repo_multilib = on;
        else if (str_ieq(rt[i].id, "testing")) p.repo_testing = on;
    }

    /* 7. NVIDIA — with explanations */
    printf("\n  --- NVIDIA driver ---\n");
    size_t nn = 0;
    const NvChoice *nv = catalog_nv_choices(distro->id, &nn);
    NvDriver rec = catalog_nv_recommended(distro->id);
    for (size_t i = 0; i < nn; i++) {
        printf("  %2zu) %s%s\n", i + 1, nv[i].summary,
               nv[i].driver == rec ? "   [RECOMMENDED]" : "");
        printf("      cards: %s\n", nv[i].cards);
    }
    char *ns = ask("Driver number (1 = no driver typical):", "1");
    size_t nvi = (size_t)atoi(ns) - 1;
    free(ns);
    if (nvi < nn) p.nv_driver = nv[nvi].driver;
    if (p.nv_driver == NV_PROPRIETARY || p.nv_driver == NV_OPEN) {
        printf("  Modeset (KMS) is recommended for smooth Wayland/TTY switching.\n");
        p.nv_modeset = ask_yesno("  Enable modeset? (Y/n)", true);
    }

    /* 8. desktop */
    printf("\n  --- Desktop environment ---\n");
    static const struct { DesktopId id; const char *label; } des[] = {
        { DESKTOP_NONE, "No desktop (console only)" },
        { DESKTOP_GNOME, "GNOME" },
        { DESKTOP_PLASMA, "KDE Plasma" },
        { DESKTOP_XFCE, "Xfce" },
        { DESKTOP_LXQT, "LXQt" },
        { DESKTOP_CINNAMON, "Cinnamon" },
        { DESKTOP_MATE, "MATE" },
        { DESKTOP_BUDGIE, "Budgie" },
        { DESKTOP_HYPRLAND, "Hyprland" },
        { DESKTOP_SWAY, "Sway" },
        { DESKTOP_I3, "i3" },
    };
    for (size_t i = 0; i < sizeof des / sizeof des[0]; i++) {
        const DeChoice *de = catalog_de_for(distro->id, des[i].id);
        printf("  %2zu) %-28s %s\n", i + 1, des[i].label,
               de ? "" : "(not offered on this distro)");
    }
    char *des_sel = ask("Desktop number:", "2");
    size_t dei = (size_t)atoi(des_sel) - 1;
    free(des_sel);
    if (dei < sizeof des / sizeof des[0])
        p.desktop = des[dei].id;
    if (p.desktop != DESKTOP_NONE) {
        const DeChoice *de = catalog_de_for(distro->id, p.desktop);
        snprintf(p.display_manager, sizeof p.display_manager, "%s", de ? de->display_manager : "none");
    } else {
        snprintf(p.display_manager, sizeof p.display_manager, "none");
    }

    /* 9. bootloader — firmware-aware */
    printf("\n  --- Bootloader (%s) ---\n", sys_is_uefi() ? "UEFI" : "BIOS/MBR");
    BootloaderOptions bo = bootloader_available(sys_is_uefi());
    static const Bootloader bls[] = { BOOTLOADER_GRUB, BOOTLOADER_LIMINE,
                                      BOOTLOADER_SYSTEMD_BOOT, BOOTLOADER_EFISTUB };
    const char *names[] = { "GRUB", "Limine", "systemd-boot", "EFISTUB" };
    bool offered[4] = { bo.grub, bo.limine, bo.systemd_boot, bo.efistub };
    int shown = 0;
    for (int i = 0; i < 4; i++) {
        if (offered[i]) {
            printf("  %d) %s\n", ++shown, names[i]);
            /* remember mapping index -> enum */
        }
    }
    char *bs = ask("Bootloader number:", "1");
    int bsel = atoi(bs) - 1;
    free(bs);
    /* map selection back to the offered order */
    int k = 0;
    for (int i = 0; i < 4; i++) {
        if (offered[i]) {
            if (k == bsel) { p.bootloader = bls[i]; break; }
            k++;
        }
    }

    p.ssh_enabled = ask_yesno("Enable SSH server? (y/N)", false);

    /* privilege escalation (phase 4) */
    printf("\n  Privilege escalation:\n");
    const char *tools[] = { "none  — unprivileged user, no sudo/doas",
                          "sudo  — the classic, available everywhere",
                          "doas  — small sudo replacement (opendoas)" };
    int t = ask_index("Escalation tool:", tools, 3, 1);
    p.esc_tool = (t == 2) ? ESC_SUDO : (t == 3) ? ESC_DOAS : ESC_NONE;
    if (p.esc_tool != ESC_NONE) {
        p.user_privileged = ask_yesno(
            "Make this user an administrator (wheel/sudo group)? (Y/n)", true);
        if (p.user_privileged) {
            p.esc_passwordless = ask_yesno(
                "Passwordless root for this user? (y/N)  "
                "[DANGEROUS: anyone with this account gets root, no password]", false);
            if (p.esc_passwordless)
                printf("  !! passwordless escalation chosen — this is your "
                       "explicit decision, not a default\n");
        }
    }

    /* validate + summary */
    char *verr = profile_validate(&p, sys_is_uefi());
    if (verr) {
        fprintf(stderr, "\n  Profile problem: %s\n", verr);
        free(verr);
        return LINGUA_EXIT_BADJSON;
    }

    /* export offer */
    if (ask_yesno("\n  Export this as a JSON profile before installing? (y/N)", false)) {
        char *path = ask("  Save to:", "lingua-profile.json");
        char *serr = NULL;
        if (profile_save_file(&p, path, &serr))
            printf("  saved to %s\n", path);
        else
            fprintf(stderr, "  save failed: %s\n", serr ? serr : "?");
        free(serr);
        free(path);
    }

    /* confirm */
    printf("\n  %s will be installed to %s (%s).\n", distro->name, p.target_disk,
           part_mode_str(p.part_mode));
    if (!ask_yesno("  ERASE AND PROCEED? Type 'yes' to confirm:", false)) {
        printf("  aborted.\n");
        return LINGUA_EXIT_OK;
    }

    char *ierr = NULL;
    log_progress_set_total(20);
    if (!install_execute(&p, &ierr)) {
        fprintf(stderr, "\n  INSTALL FAILED: %s\n", ierr ? ierr : "?");
        free(ierr);
        return LINGUA_EXIT_FAILED;
    }
    printf("\n  Done. Reboot into the new system.\n");
    return LINGUA_EXIT_OK;
}

/* ------------------------------------------------------------- subcommands */

static int cmd_apply(const char *path)
{
    LinguaProfile p;
    char *err = NULL;
    if (!profile_load_file(&p, path, &err)) {
        fprintf(stderr, "lingua: %s\n", err ? err : "?");
        free(err);
        return LINGUA_EXIT_BADJSON;
    }
    char *verr = profile_validate(&p, sys_is_uefi());
    if (verr) {
        fprintf(stderr, "lingua: profile invalid: %s\n", verr);
        free(verr);
        return LINGUA_EXIT_BADJSON;
    }
    printf("Applying profile %s — %s %s onto %s\n", path, p.distro, p.release, p.target_disk);
    if (!ask_yesno("Proceed? (y/N)", false)) return LINGUA_EXIT_OK;
    if (!install_execute(&p, &err)) {
        fprintf(stderr, "install failed: %s\n", err ? err : "?");
        free(err);
        return LINGUA_EXIT_FAILED;
    }
    printf("Install complete.\n");
    return LINGUA_EXIT_OK;
}

static int cmd_dryrun(const char *path)
{
    LinguaProfile p;
    char *err = NULL;
    if (!profile_load_file(&p, path, &err)) {
        fprintf(stderr, "lingua: %s\n", err ? err : "?");
        free(err);
        return LINGUA_EXIT_BADJSON;
    }
    if (!install_dry_run(&p, &err)) {
        fprintf(stderr, "lingua: %s\n", err ? err : "?");
        free(err);
        return LINGUA_EXIT_FAILED;
    }
    return LINGUA_EXIT_OK;
}

static int cmd_export(void)
{
    LinguaProfile p;
    profile_defaults(&p, "debian");
    char *err = NULL;
    char *path = "lingua-profile.json";
    if (profile_save_file(&p, path, &err)) {
        printf("template exported to %s\n", path);
        return LINGUA_EXIT_OK;
    }
    fprintf(stderr, "export failed: %s\n", err ? err : "?");
    return LINGUA_EXIT_FAILED;
}

/* client mode: talk to a running linguad like the GUI does */
static int cmd_client(void)
{
    const char *sock_path = ipc_socket_path();
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", sock_path);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        fprintf(stderr, "lingua: cannot connect to linguad at %s\n", sock_path);
        return LINGUA_EXIT_FAILED;
    }
    ipc_write_line(fd, "{\"op\":\"ping\",\"id\":1}");
    char *line = ipc_read_line(fd, NULL);
    if (line) {
        printf("%s\n", line);
        free(line);
    }
    ipc_write_line(fd, "{\"op\":\"distros\",\"id\":2}");
    line = ipc_read_line(fd, NULL);
    if (line) {
        printf("%s\n", line);
        free(line);
    }
    close(fd);
    return LINGUA_EXIT_OK;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc >= 2) {
        if (str_ieq(argv[1], "apply") && argc >= 3)   return cmd_apply(argv[2]);
        if (str_ieq(argv[1], "dryrun") && argc >= 3)  return cmd_dryrun(argv[2]);
        if (str_ieq(argv[1], "export"))               return cmd_export();
        if (str_ieq(argv[1], "client"))               return cmd_client();
        if (str_ieq(argv[1], "--help") || str_ieq(argv[1], "-h")) {
            printf("usage: lingua [apply <profile.json> | dryrun <profile.json> | "
                   "export | client | --version]\n"
                   "       lingua            interactive wizard (advanced users)\n");
            return 0;
        }
        if (str_ieq(argv[1], "--version")) {
            printf("lingua %s (kernel %s ISO)\n", LINGUA_VERSION, LINGUA_KERNEL_VER);
            return 0;
        }
    }
    return cmd_wizard();
}
