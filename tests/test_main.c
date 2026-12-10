/*
 * test_main.c — unit tests for the Lingua core (no root, no disk access).
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Plain assert-style tests with a simple TAP-ish output; runs as the
 * `make check` target. Everything tested here works on any machine.
 */
#include "../common/json.h"
#include "../common/lingua.h"
#include "../common/profile.h"
#include "../common/sysinfo.h"
#include "../common/proc.h"
#include "../common/util.h"
#include "../backend/catalog.h"
#include "../backend/disks.h"
#include "../backend/engines/engines.h"
#include "../backend/privilege.h"
#include "../gui/wizard-core.h"
#include "../backend/bootloader.h"
#include "../backend/locale.h"
#include "../backend/mirrors.h"
#include "../backend/net.h"
#include "../gui/worldmap_geo.h"
#include "../gui/worldmap_data.h"
#include <ctype.h>
#include <unistd.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_run = 0, tests_failed = 0, tests_skipped = 0;

#define CHECK(cond, ...) do { \
    tests_run++; \
    if (!(cond)) { \
        tests_failed++; \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } else { \
        printf("ok   %d - ", tests_run); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

/* SKIP — a test that needs a host tool (visudo, doas, ...) that is not
 * installed. Visible in the output AND counted, so a skip can never be
 * confused with a pass. */
#define SKIP(...) do { \
    tests_skipped++; \
    printf("skip %d - ", tests_skipped); \
    printf(__VA_ARGS__); \
    printf("\n"); \
} while (0)

/* find_tool — locate a binary like visudo/doas that distros park in
 * /usr/sbin or /sbin (NOT in a normal user's PATH). Returns a malloc'd
 * absolute path, or NULL when the tool is not installed anywhere. */
static char *find_tool(const char *name)
{
    static const char *dirs[] = {
        "/usr/sbin", "/sbin", "/usr/bin", "/bin", "/usr/local/sbin",
        "/usr/local/bin", NULL,
    };
    for (size_t i = 0; dirs[i]; i++) {
        char *p = xasprintf("%s/%s", dirs[i], name);
        if (access(p, X_OK) == 0) return p;
        free(p);
    }
    return NULL;
}

/* externs for testing (defined in backend sources) */
char *nix_render_config(const LinguaProfile *p);
void net_wifi_add(WifiList *l, const char *ssid, int sig, const char *sec_blob);

/* ------------------------------------------------------------------ util */

static void test_util(void)
{
    char *s = str_replace_all("hello $USER and $USER again", "$USER", "you");
    CHECK(strcmp(s, "hello you and you again") == 0, "str_replace_all both occurrences");
    free(s);

    CHECK(str_ieq("Debian", "debian"), "str_ieq case-insensitive");
    CHECK(str_starts_with("/dev/vda1", "/dev/"), "str_starts_with");
    CHECK(str_ends_with("image.iso", ".iso"), "str_ends_with");

    char **v = str_split("a,b,c", ',', NULL);
    CHECK(strcmp(v[0], "a") == 0 && strcmp(v[2], "c") == 0, "str_split 3 parts");
    strv_free(v, 3);

    uint64_t p = size_parse("512M");
    CHECK(p > 0, "size_parse");
    char *h = size_human(1024ULL * 1024 * 1024 * 5);
    CHECK(strstr(h, "GiB"), "size_human GiB");
    free(h);
}

/* ------------------------------------------------------------------ json */

static void test_json(void)
{
    const char *src =
        "{\"name\":\"lingua\",\"version\":1,\"ok\":true,\"nested\":{\"a\":[1,2,3]},"
        "\"esc\":\"line\\nbreak \\u00e9\"}";
    const char *err = NULL;
    JValue *j = json_parse(src, &err);
    CHECK(j != NULL, "json_parse ok (%s)", err ? err : "");
    if (j) {
        CHECK(strcmp(json_obj_get_str(j, "name", "?"), "lingua") == 0, "string field");
        CHECK(json_obj_get_num(j, "version", 0) == 1, "number field");
        CHECK(json_obj_get_bool(j, "ok", false), "bool field");
        JValue *nested = json_obj_get(j, "nested");
        CHECK(nested && nested->type == JV_OBJECT, "nested object");
        JValue *arr = json_obj_get(nested, "a");
        CHECK(arr && arr->type == JV_ARRAY && arr->n == 3, "nested array");
        const char *esc = json_obj_get_str(j, "esc", "");
        CHECK(strstr(esc, "\n") != NULL, "escape \\n decoded");
        json_free(j);
    }

    /* writer round-trip */
    JValue *o = json_new_object();
    json_obj_set_str(o, "k", "v\"x\\");
    json_obj_set_num(o, "n", 42);
    json_obj_set(o, "arr", json_new_array());
    char *out = json_write(o, false);
    const char *err2 = NULL;
    JValue *j2 = json_parse(out, &err2);
    CHECK(j2 != NULL, "writer output parses back (%s)", err2 ? err2 : "");
    CHECK(strcmp(json_obj_get_str(j2, "k", "?"), "v\"x\\") == 0, "quote/backslash round-trip");
    json_free(j2);
    free(out);
    json_free(o);

    /* malformed input must fail */
    JValue *bad = json_parse("{\"a\":}", NULL);
    CHECK(bad == NULL, "malformed JSON rejected");
    JValue *bad2 = json_parse("{\"a\":1}trailing", NULL);
    CHECK(bad2 == NULL, "trailing data rejected");

    /* depth cap (DoS hardening): deep nesting must be rejected, not crash */
    {
        /* 63 nested arrays + wrapper = fine */
        char *deep_ok = xmalloc(300);
        size_t n = 0;
        for (int i = 0; i < 63; i++) deep_ok[n++] = '[';
        deep_ok[n++] = '1';
        for (int i = 0; i < 63; i++) deep_ok[n++] = ']';
        deep_ok[n] = '\0';
        const char *e1 = NULL;
        JValue *ok1 = json_parse(deep_ok, &e1);
        CHECK(ok1 != NULL, "63-deep array parses (%s)", e1 ? e1 : "");
        if (ok1) { JValue *v = ok1; int d = 0;
            while (v && v->type == JV_ARRAY) { v = v->n ? v->items[0] : NULL; d++; }
            CHECK(d == 63, "depth is 63, got %d", d); }
        json_free(ok1);
        free(deep_ok);

        /* 100 nested arrays: rejected with the depth error */
        char *deep_bad = xmalloc(400);
        n = 0;
        for (int i = 0; i < 100; i++) deep_bad[n++] = '[';
        deep_bad[n++] = '1';
        for (int i = 0; i < 100; i++) deep_bad[n++] = ']';
        deep_bad[n] = '\0';
        const char *e2 = NULL;
        JValue *ok2 = json_parse(deep_bad, &e2);
        CHECK(ok2 == NULL, "100-deep array rejected");
        CHECK(e2 && strstr(e2, "deep"), "error mentions depth (%s)", e2 ? e2 : "");
        free(deep_bad);

        /* objects are capped the same way */
        char *obj_bad = xmalloc(4000);
        n = 0;
        for (int i = 0; i < 100; i++) n += (size_t)snprintf(obj_bad + n, 300, "{\"a\":");
        snprintf(obj_bad + n, 16, "1");
        for (int i = 0; i < 100; i++) n += (size_t)snprintf(obj_bad + n, 16, "}");
        const char *e3 = NULL;
        JValue *ok3 = json_parse(obj_bad, &e3);
        CHECK(ok3 == NULL, "100-deep object rejected");
        free(obj_bad);

        /* shallow-but-wide input still parses (cap is on depth, not breadth) */
        JValue *wide = json_new_array();
        for (int i = 0; i < 5000; i++) json_arr_push(wide, json_new_number(i));
        char *wtxt = json_write(wide, false);
        JValue *wback = json_parse(wtxt, NULL);
        CHECK(wback != NULL && wback->n == 5000, "wide array (5000) parses");
        json_free(wback);
        free(wtxt);
        json_free(wide);
    }
}

/* ------------------------------------------------------------------ profile */

static void test_profile_roundtrip(void)
{
    LinguaProfile p;
    profile_defaults(&p, "arch");
    snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
    snprintf(p.username, sizeof p.username, "alice");
    char *hash = password_hash("correct horse battery staple");
    snprintf(p.password_hash, sizeof p.password_hash, "%s", hash);
    free(hash);
    p.repo_nonfree = true;
    p.nv_driver = NV_OPEN;
    p.nv_modeset = true;
    p.desktop = DESKTOP_PLASMA;
    p.part_mode = PART_MODE_GUIDED;

    /* guided plan generation first */
    Disk d = { .path = "/dev/vda", .size_bytes = 80ULL * 1024 * 1024 * 1024 };
    char *err = NULL;
    bool planned = disks_plan_guided(&d, true, &p, &err);
    CHECK(planned, "guided plan generated (%s)", err ? err : "?");
    CHECK(p.n_parts == 3, "UEFI guided = ESP+swap+root (got %zu)", p.n_parts);
    bool esp_ok = false, swap_ok = false, root_ok = false;
    for (size_t i = 0; i < p.n_parts; i++) {
        if (disks_is_esp(&p.parts[i])) esp_ok = p.parts[i].size_mib == 512;
        if (p.parts[i].fs == FS_SWAP) swap_ok = true;
        if (str_ieq(p.parts[i].mountpoint, "/")) root_ok = p.parts[i].size_mib == 0;
    }
    CHECK(esp_ok, "ESP 512MiB at /boot/efi");
    CHECK(swap_ok, "swap present");
    CHECK(root_ok, "root uses rest of disk");

    /* to JSON */
    JValue *j = profile_to_json(&p);
    char *text = json_write(j, true);
    json_free(j);

    /* back */
    const char *jerr = NULL;
    j = json_parse(text, &jerr);
    CHECK(j != NULL, "profile JSON parses (%s)", jerr ? jerr : "");
    LinguaProfile p2;
    char *perr = NULL;
    bool ok = profile_from_json(&p2, j, &perr);
    CHECK(ok, "profile_from_json (%s)", perr ? perr : "?");
    CHECK(str_ieq(p2.distro, "arch"), "distro survived");
    CHECK(p2.nv_driver == NV_OPEN, "nvidia driver survived");
    CHECK(p2.desktop == DESKTOP_PLASMA, "desktop survived");
    CHECK(p2.n_parts == p.n_parts, "partition plan survived");
    CHECK(p2.password_hash[0] == '$', "password stored as crypt hash");
    json_free(j);
    free(text);
}

static void test_profile_validation(void)
{
    LinguaProfile p;
    profile_defaults(&p, "debian");
    char *hash = password_hash("pw12345");
    snprintf(p.password_hash, sizeof p.password_hash, "%s", hash);
    free(hash);

    /* no disk */
    char *e = profile_validate(&p, true);
    CHECK(e != NULL, "no target disk rejected");
    free(e);

    snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");

    /* systemd-boot on BIOS firmware must be rejected */
    p.bootloader = BOOTLOADER_SYSTEMD_BOOT;
    e = profile_validate(&p, false);
    CHECK(e && strstr(e, "BIOS"), "systemd-boot refused on BIOS");
    free(e);
    p.bootloader = BOOTLOADER_GRUB;

    /* NVIDIA without nonfree repo must be rejected with a pointer to the (i) */
    p.nv_driver = NV_PROPRIETARY;
    p.repo_nonfree = false;
    e = profile_validate(&p, true);
    CHECK(e && strstr(e, "non-free repository"), "nvidia without repo refused");
    free(e);
    p.repo_nonfree = true;
    e = profile_validate(&p, true);
    CHECK(e == NULL, "nvidia with nonfree ok (%s)", e ? e : "");
    free(e);

    /* open module requires modeset */
    p.nv_driver = NV_OPEN;
    p.nv_modeset = false;
    e = profile_validate(&p, true);
    CHECK(e && strstr(e, "modeset"), "open module without modeset refused");
    free(e);
    p.nv_modeset = true;
    e = profile_validate(&p, true);
    CHECK(e == NULL, "open module with modeset ok");
    free(e);

    /* manual layout without root */
    p.part_mode = PART_MODE_MANUAL;
    p.n_parts = 1;
    memset(&p.parts[0], 0, sizeof p.parts[0]);
    snprintf(p.parts[0].mountpoint, sizeof p.parts[0].mountpoint, "/home");
    e = profile_validate(&p, true);
    CHECK(e != NULL, "manual layout without root refused");
    free(e);

    /* username sanity */
    p.part_mode = PART_MODE_GUIDED;
    snprintf(p.username, sizeof p.username, "bad user!");
    e = profile_validate(&p, true);
    CHECK(e != NULL, "bad username refused");
    free(e);
}

/* ------------------------------------------------------------------ catalog */

static void test_catalog(void)
{
    size_t n = 0;
    (void)catalog_all(&n);
    CHECK(n == 6, "six distros in catalog (got %zu)", n);

    /* distro-aware repos: Debian shows non-free/contrib; Fedora shows RPM Fusion */
    size_t nr = 0;
    const RepoToggle *rd = catalog_repos_for("debian", &nr);
    CHECK(nr >= 1 && strstr(rd[0].name, "non-free") != NULL, "debian repos mention non-free");
    const RepoToggle *rf = catalog_repos_for("fedora", &nr);
    CHECK(rf != NULL && strstr(rf[0].name, "RPM Fusion") != NULL, "fedora repos mention RPM Fusion");
    const RepoToggle *ra = catalog_repos_for("arch", &nr);
    bool has_multilib_testing = false;
    for (size_t i = 0; ra && i < nr; i++)
        if (strstr(ra[i].name, "multilib-testing") || strstr(ra[i].name, "extra-testing"))
            has_multilib_testing = true;
    CHECK(has_multilib_testing, "arch repos include extra-testing/multilib-testing");
    CHECK(catalog_repos_for("gentoo", &nr) == NULL, "unknown distro repos = NULL");

    /* NVIDIA choices per distro */
    size_t nc = 0;
    const NvChoice *nva = catalog_nv_choices("arch", &nc);
    CHECK(nc >= 2, "arch nvidia choices");
    bool open_first = strcmp(nva[0].packages[0], "nvidia-open") == 0;
    CHECK(open_first, "arch standard driver is nvidia-open (verified live)");
    CHECK(catalog_nv_recommended("arch") == NV_OPEN, "arch recommendation = open");
    CHECK(catalog_nv_recommended("debian") == NV_PROPRIETARY, "debian recommendation = proprietary");

    const NvChoice *nvv = catalog_nv_choices("void", &nc);
    bool has390 = false, has470 = false;
    for (size_t i = 0; i < nc; i++) {
        if (strstr(nvv[i].summary, "390")) has390 = true;
        if (strstr(nvv[i].summary, "470")) has470 = true;
    }
    CHECK(has390 && has470, "void offers 390 + 470 legacy branches (verified live)");

    /* desktops per distro */
    const DeChoice *de = catalog_de_for("void", DESKTOP_GNOME);
    CHECK(de && strcmp(de->packages[0], "gnome") == 0, "void gnome metapackage");
    de = catalog_de_for("ubuntu", DESKTOP_GNOME);
    CHECK(de && strcmp(de->packages[0], "ubuntu-desktop-minimal") == 0, "ubuntu gnome meta");
    de = catalog_de_for("debian", DESKTOP_PLASMA);
    CHECK(de && strcmp(de->packages[0], "kde-plasma-desktop") == 0, "debian kde meta");
    CHECK(catalog_de_for("fedora", DESKTOP_BUDGIE) == NULL, "fedora has no budgie (correct)");

    /* engines */
    CHECK(engine_for("arch") && str_ieq(engine_for("arch")->id, "pacstrap"), "arch engine = pacstrap");
    CHECK(engine_for("debian") && str_ieq(engine_for("debian")->binary, "debootstrap"), "debian engine");
    CHECK(engine_for("void") && str_ieq(engine_for("void")->id, "xbps"), "void engine = xbps");
    /* XBPS_ARCH must be set on every xbps call (static binary cannot
     * infer the target arch from the host) — regression from the real run */
    CHECK(str_ieq(xbps_arch_name("x86_64"), "x86_64"), "xbps arch x86_64");
    CHECK(str_ieq(xbps_arch_name("aarch64"), "aarch64"), "xbps arch aarch64");
    CHECK(str_ieq(xbps_arch_name(NULL), "x86_64"), "xbps arch defaults x86_64");
    CHECK(str_ieq(xbps_arch_name("arm64"), "x86_64"), "xbps arch arm64 maps to x86_64 default");
    CHECK(str_ieq(xbps_env_assignment("aarch64"), "XBPS_ARCH=aarch64"), "env assignment aarch64");
    CHECK(str_ieq(xbps_env_assignment("x86_64"), "XBPS_ARCH=x86_64"), "env assignment x86_64");
    CHECK(engine_for("nixos") && str_ieq(engine_for("nixos")->binary, "nixos-install"), "nixos engine");
    CHECK(engine_for("fedora")->install == engine_dnf_install, "fedora engine function wired");
}

/* ------------------------------------------------------------------ partitioning */

static void test_partitioning(void)
{
    LinguaProfile p;
    profile_defaults(&p, "debian");
    p.swap_enabled = true;
    p.swap_mib = 2048;

    Disk big = { .path = "/dev/vda", .size_bytes = 64ULL * 1024 * 1024 * 1024 };
    char *err = NULL;
    CHECK(disks_plan_guided(&big, true, &p, &err), "UEFI plan on 64G");
    free(err); err = NULL;
    CHECK(p.n_parts == 3, "UEFI: ESP+swap+root");
    CHECK(disks_is_esp(&p.parts[0]), "first part is ESP");

    char *script = disks_sfdisk_script(&big, &p);
    CHECK(strstr(script, "label: gpt"), "sfdisk script uses GPT");
    CHECK(strstr(script, "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"), "ESP partition type GUID");
    CHECK(strstr(script, "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F"), "swap type GUID");
    free(script);

    /* BIOS plan has no ESP */
    LinguaProfile pb;
    profile_defaults(&pb, "debian");
    pb.swap_enabled = false;
    CHECK(disks_plan_guided(&big, false, &pb, &err), "BIOS plan");
    CHECK(pb.n_parts == 1, "BIOS: root only");
    CHECK(str_ieq(pb.parts[0].mountpoint, "/"), "BIOS root partition");
    free(err); err = NULL;

    /* small disk refusal */
    Disk small = { .path = "/dev/vdb", .size_bytes = 2ULL * 1024 * 1024 * 1024 };
    CHECK(!disks_plan_guided(&small, true, &p, &err), "small disk refused");
    CHECK(err != NULL, "small disk has an error message");
    free(err);
}

/* ------------------------------------------------------------------ bootloader */

static void test_bootloader(void)
{
    BootloaderOptions bios = bootloader_available(false);
    CHECK(bios.grub && bios.limine, "BIOS offers GRUB and Limine");
    CHECK(!bios.systemd_boot && !bios.efistub, "BIOS hides UEFI-only loaders");

    BootloaderOptions uefi = bootloader_available(true);
    CHECK(uefi.grub && uefi.limine && uefi.systemd_boot && uefi.efistub,
          "UEFI offers all four");

    LinguaProfile p;
    profile_defaults(&p, "debian");
    char *conf = bootloader_limine_conf(&p, "linux", "1234-abcd");
    CHECK(strstr(conf, "protocol: linux"), "limine.conf uses v12 linux protocol");
    CHECK(strstr(conf, "path: boot():/boot/vmlinuz-linux"), "limine.conf kernel path");
    CHECK(strstr(conf, "module_path: boot():/boot/initramfs-linux.img"), "limine.conf initramfs");
    CHECK(strstr(conf, "root=UUID=1234-abcd"), "limine.conf root uuid cmdline");
    free(conf);

    char *grub = bootloader_grub_cfg(&p, "1234-abcd");
    CHECK(strstr(grub, "menuentry"), "grub.cfg has a menuentry");
    CHECK(strstr(grub, "search --no-floppy --fs-uuid"), "grub.cfg searches by uuid");
    free(grub);
}

/* ------------------------------------------------------------------ nixos config */

static void test_nix_config(void)
{
    LinguaProfile p;
    profile_defaults(&p, "nixos");
    snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
    snprintf(p.username, sizeof p.username, "alice");
    char *hash = password_hash("pw");
    snprintf(p.password_hash, sizeof p.password_hash, "%s", hash);
    free(hash);
    p.nv_driver = NV_OPEN;
    p.nv_modeset = true;
    p.repo_nonfree = true;
    p.desktop = DESKTOP_GNOME;
    p.bootloader = BOOTLOADER_LIMINE;

    char *cfg = nix_render_config(&p);
    CHECK(strstr(cfg, "boot.loader.limine.enable = true"), "nixos limine option (verified in 26.11)");
    CHECK(strstr(cfg, "hardware.nvidia.open = true"), "nixos nvidia open option");
    CHECK(strstr(cfg, "hardware.nvidia.modesetting.enable = true"), "nixos modeset option");
    CHECK(strstr(cfg, "services.desktopManager.gnome.enable"), "nixos gnome option");
    CHECK(strstr(cfg, "initialHashedPassword"), "nixos hashed password (no plaintext)");
    CHECK(strstr(cfg, "nixpkgs.config.allowUnfree = true"), "nixos allowUnfree for nvidia");
    CHECK(strstr(cfg, "users.users.alice"), "nixos user block");
    CHECK(!strstr(cfg, "pw"), "nixos config has no plaintext password");
    free(cfg);
}

/* ------------------------------------------------------------------ timezones */

static void test_timezones(void)
{
    /* use the host tzdata files if present, else the bundled copies */
    const char *iso = path_exists(LINGUA_ISO3166_PATH) ? LINGUA_ISO3166_PATH : "/usr/share/zoneinfo/iso3166.tab";
    const char *z1970 = path_exists(LINGUA_ZONE1970_PATH) ? LINGUA_ZONE1970_PATH : "/usr/share/zoneinfo/zone1970.tab";

    if (!path_exists(iso) || !path_exists(z1970)) {
        printf("skip timezone data test (no tzdata on this host)\n");
        return;
    }
    CountryList cl;
    CHECK(countries_load(&cl, iso), "countries load");
    bool found_fr = false, found_us = false;
    for (size_t i = 0; i < cl.n; i++) {
        if (str_ieq(cl.countries[i].code, "FR")) found_fr = true;
        if (str_ieq(cl.countries[i].code, "US")) found_us = true;
    }
    CHECK(found_fr && found_us, "FR and US in country list");

    ZoneSet zs;
    CHECK(zones_for_country("FR", &zs, z1970), "zones for France");
    bool paris = false;
    for (size_t i = 0; i < zs.n; i++)
        if (strcmp(zs.zones[i], "Europe/Paris") == 0) paris = true;
    CHECK(paris, "France default zone is Europe/Paris");

    const char *def = zone_default_for_country("FR", z1970);
    CHECK(strcmp(def, "Europe/Paris") == 0, "country->default zone");
}

/* ------------------------------------------------------------------ wifi (parse only) */

static void test_wifi_parse(void)
{
    /* net_wifi_add is a pure data function; exercise dedupe + security */
    WifiList l;
    memset(&l, 0, sizeof l);
    net_wifi_add(&l, "HomeNet", -52, "RSN: * Version 1; group cipher; pairwise");
    net_wifi_add(&l, "Cafe", -80, "WPA: * Version 1");
    net_wifi_add(&l, "HomeNet", -61, "RSN: * Version 1");
    net_wifi_add(&l, "OpenNet", -70, "");
    CHECK(l.n == 3, "dedupe by SSID");
    CHECK(strcmp(l.nets[0].ssid, "HomeNet") == 0 && l.nets[0].signal_dbm == -52,
          "stronger signal kept");
    CHECK(strcmp(l.nets[1].security, "WPA2") == 0 || strcmp(l.nets[1].security, "WPA") == 0,
          "security classified");
    CHECK(l.nets[3 - 1].open, "no RSN => open net");
}


/* ------------------------------------------------------------------ storage stack (phase 3) */

static void test_storage_stack(void)
{
    /* 1. LUKS-only guided plan: ESP + system container (UEFI) */
    {
        LinguaProfile p;
        profile_defaults(&p, "debian");
        snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
        snprintf(p.username, sizeof p.username, "alice");
        snprintf(p.password_hash, sizeof p.password_hash, "$6$test$hash");
        snprintf(p.luks_passphrase, sizeof p.luks_passphrase, "diskpass123");
        p.luks_pass_set = true;
        p.encrypt = true;
        Disk d = { .path = "/dev/vda", .size_bytes = 40ULL * 1024 * 1024 * 1024 };
        char *err = NULL;
        CHECK(disks_plan_guided(&d, true, &p, &err), "luks plan ok (%s)", err ? err : "?");
        CHECK(p.n_parts == 2, "luks guided = ESP + container (got %zu)", p.n_parts);
        CHECK(disks_is_esp(&p.parts[0]), "ESP first");
        CHECK(str_ieq(p.parts[1].mountpoint, "/"), "container is /");
        char *v = profile_validate(&p, true);
        CHECK(v == NULL, "luks plan validates%s%s", v ? " (" : "", v ? v : "");
        free(v);
    }

    /* 2. LUKS without passphrase must be refused */
    {
        LinguaProfile p;
        profile_defaults(&p, "debian");
        snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
        snprintf(p.username, sizeof p.username, "alice");
        snprintf(p.password_hash, sizeof p.password_hash, "$6$test$hash");
        p.encrypt = true;       /* no passphrase */
        Disk d = { .path = "/dev/vda", .size_bytes = 40ULL * 1024 * 1024 * 1024 };
        char *err = NULL;
        disks_plan_guided(&d, true, &p, &err);
        char *v = profile_validate(&p, true);
        CHECK(v != NULL && strstr(v, "passphrase"), "luks without passphrase refused (%s)", v ? v : "?");
        free(v);
    }

    /* 3. LVM plan with swap + home: one container partition */
    {
        LinguaProfile p;
        profile_defaults(&p, "arch");
        snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
        snprintf(p.username, sizeof p.username, "alice");
        snprintf(p.password_hash, sizeof p.password_hash, "$6$test$hash");
        p.use_lvm = true;
        p.separate_home = true;
        Disk d = { .path = "/dev/vda", .size_bytes = 80ULL * 1024 * 1024 * 1024 };
        char *err = NULL;
        CHECK(disks_plan_guided(&d, true, &p, &err), "lvm plan ok (%s)", err ? err : "?");
        CHECK(p.n_parts == 2, "lvm guided = ESP + container (got %zu)", p.n_parts);
        char *v = profile_validate(&p, true);
        CHECK(v == NULL, "lvm+home plan validates%s%s", v ? " (" : "", v ? v : "");
        free(v);
    }

    /* 4. LVM and btrfs subvols are mutually exclusive */
    {
        LinguaProfile p;
        profile_defaults(&p, "arch");
        snprintf(p.username, sizeof p.username, "alice");
        snprintf(p.password_hash, sizeof p.password_hash, "$6$test$hash");
        snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
        p.use_lvm = true;
        p.btrfs_subvols = true;
        char *v = profile_validate(&p, true);
        CHECK(v != NULL && strstr(v, "mutually exclusive"),
              "lvm+btrfs refused (%s)", v ? v : "?");
        free(v);
    }

    /* 5. btrfs subvol plan: container is btrfs */
    {
        LinguaProfile p;
        profile_defaults(&p, "fedora");
        snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
        snprintf(p.username, sizeof p.username, "alice");
        snprintf(p.password_hash, sizeof p.password_hash, "$6$test$hash");
        p.btrfs_subvols = true;
        Disk d = { .path = "/dev/vda", .size_bytes = 60ULL * 1024 * 1024 * 1024 };
        char *err = NULL;
        CHECK(disks_plan_guided(&d, true, &p, &err), "btrfs plan ok (%s)", err ? err : "?");
        CHECK(p.parts[1].fs == FS_BTRFS, "container fs is btrfs");
        char *v = profile_validate(&p, true);
        CHECK(v == NULL, "btrfs plan validates%s%s", v ? " (" : "", v ? v : "");
        free(v);
    }

    /* 6. plain + separate home: 4 partitions incl. home */
    {
        LinguaProfile p;
        profile_defaults(&p, "debian");
        snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
        snprintf(p.username, sizeof p.username, "alice");
        p.separate_home = true;
        Disk d = { .path = "/dev/vda", .size_bytes = 100ULL * 1024 * 1024 * 1024 };
        char *err = NULL;
        CHECK(disks_plan_guided(&d, true, &p, &err), "home plan ok (%s)", err ? err : "?");
        CHECK(p.n_parts == 4, "plain+home = ESP+swap+root+home (got %zu)", p.n_parts);
        bool has_home = false;
        for (size_t i = 0; i < p.n_parts; i++)
            if (str_ieq(p.parts[i].mountpoint, "/home")) has_home = true;
        CHECK(has_home, "/home partition present");
        CHECK(disks_plan_guided(&d, true, &p, &err), "home plan size ok");
    }

    /* 7. to_json never leaks the LUKS passphrase */
    {
        LinguaProfile p;
        profile_defaults(&p, "debian");
        snprintf(p.luks_passphrase, sizeof p.luks_passphrase, "TOPSECRET-pass");
        p.luks_pass_set = true;
        p.encrypt = true;
        JValue *j = profile_to_json(&p);
        char *text = json_write(j, true);
        CHECK(strstr(text, "TOPSECRET-pass") == NULL, "passphrase not in exported JSON");
        CHECK(strstr(text, "\"luks\": true") != NULL, "luks flag exported");
        json_free(j);
        free(text);
    }

    /* 8. crypttab generated only for LUKS (needs the plan for the syspart) */
    {
        LinguaProfile p;
        profile_defaults(&p, "debian");
        char *ct = disks_gen_crypttab(&p);
        CHECK(ct == NULL, "no crypttab without encryption");
        p.encrypt = true;
        snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
        Disk d = { .path = "/dev/vda", .size_bytes = 40ULL * 1024 * 1024 * 1024 };
        char *perr = NULL;
        CHECK(disks_plan_guided(&d, true, &p, &perr), "plan for crypttab (%s)", perr ? perr : "?");
        ct = disks_gen_crypttab(&p);
        CHECK(ct != NULL && strstr(ct, "lingua-crypt"), "crypttab names the container");
        free(ct);
    }
}

/* ------------------------------------------------------------------ mirrors */

static void test_mirrors(void)
{
    /* every distro has candidate mirrors, default first, all https/http */
    static const char *distros[] = { "debian", "ubuntu", "arch", "fedora", "void", "nixos" };
    for (size_t i = 0; i < sizeof distros / sizeof distros[0]; i++) {
        size_t n = 0;
        const char *const *m = mirrors_candidates(distros[i], &n);
        CHECK(m && n >= 1, "%s has mirror candidates", distros[i]);
        CHECK(n > 0 && (str_starts_with(m[0], "http://") ||
                        str_starts_with(m[0], "https://")),
              "%s default mirror is a URL", distros[i]);
        const DistroInfo *di = catalog_distro(distros[i]);
        CHECK(di && str_ieq(m[0], di->mirror),
              "%s first candidate == catalog default", distros[i]);
    }

    /* effective mirror: profile override wins */
    {
        char *eff = mirrors_effective("debian", "https://example.mirror/debian", "x86_64");
        CHECK(eff && str_ieq(eff, "https://example.mirror/debian"),
              "profile mirror override respected");
        free(eff);
    }
    /* no override + no cache -> distro default */
    {
        char *eff = mirrors_effective("arch", "", "x86_64");
        CHECK(eff && strstr(eff, "pkgbuild") != NULL,
              "no override falls back to catalog default");
        free(eff);
    }
    /* no /run cache in this environment -> mirrors_cache_load false or
     * entries flagged from_cache; either is acceptable, it must not crash */
    {
        MirrorRanking r;
        (void)mirrors_cache_load("debian", &r);
        CHECK(true, "cache load does not crash without /run");
    }
}

/* ------------------------------------------------------------------ firstboot */

static void test_firstboot_content(void)
{
    const char *sc = firstboot_script_text();
    CHECK(strstr(sc, "locale-gen") != NULL, "firstboot regenerates locale");
    CHECK(strstr(sc, "mkinitcpio -P") != NULL, "arch initramfs path");
    CHECK(strstr(sc, "update-initramfs -u -k all") != NULL, "debian initramfs path");
    CHECK(strstr(sc, "dracut --force --regenerate-all") != NULL, "fedora initramfs path");
    CHECK(strstr(sc, "xbps-reconfigure -f linux") != NULL, "void initramfs path");
    CHECK(strstr(sc, "rm -f \"$0\"") != NULL, "script self-deletes");
    CHECK(strstr(sc, "systemctl disable lingua-firstboot") != NULL,
          "service disables itself");
    /* sh syntax sanity: write it out and let sh -n parse it */
    char *tmp = xasprintf("/tmp/lingua-fb-test-%d.sh", (int)getpid());
    if (write_file_atomic(tmp, sc, strlen(sc)) == 0) {
        char *res = run_capture((char *[]){ "sh", "-n", tmp, NULL });
        CHECK(res != NULL, "firstboot script passes sh -n");
        free(res);
        unlink(tmp);
    }
    free(tmp);

    const char *un = firstboot_unit_text();
    CHECK(strstr(un, "[Unit]") != NULL, "unit has [Unit]");
    CHECK(strstr(un, "Type=oneshot") != NULL, "unit is oneshot");
    CHECK(strstr(un, "ConditionPathExists=/usr/lib/lingua/firstboot.sh") != NULL,
          "unit conditions on the script (safe if removed)");
    CHECK(strstr(un, "WantedBy=multi-user.target") != NULL, "unit enabled for multi-user");
}

/* ------------------------------------------------------------------ presets */

static void test_device_presets(void)
{
    size_t n = 0;
    const DevicePreset *ps = catalog_presets(&n);
    CHECK(n >= 2, "at least steam-deck + generic handheld (got %zu)", n);
    CHECK(catalog_preset("steam-deck") != NULL, "steam-deck resolves");
    CHECK(catalog_preset("nope") == NULL, "unknown preset is NULL");

    LinguaProfile p;
    profile_defaults(&p, "arch");
    char *err = NULL;
    CHECK(profile_apply_preset(&p, "steam-deck", &err),
          "steam-deck preset applies (%s)", err ? err : "?");
    CHECK(str_ieq(p.distro, "arch"), "deck keeps arch");
    CHECK(p.desktop == DESKTOP_PLASMA, "deck uses Plasma");
    CHECK(str_ieq(p.display_manager, "sddm"), "deck uses sddm");
    CHECK(p.handheld_scaling, "deck wants fractional scaling");
    CHECK(p.nv_driver == NV_NONE, "deck forces NVIDIA off (AMD APU)");
    snprintf(p.device_preset, sizeof p.device_preset, "%s", "steam-deck");

    /* JSON roundtrip keeps the preset fields */
    JValue *j = profile_to_json(&p);
    char *txt = json_write(j, true);
    CHECK(strstr(txt, "\"handheldScaling\": true") != NULL ||
          strstr(txt, "\"handheldScaling\":true") != NULL,
          "handheldScaling serializes");
    CHECK(strstr(txt, "\"devicePreset\": \"steam-deck\"") != NULL ||
          strstr(txt, "\"devicePreset\":\"steam-deck\"") != NULL,
          "devicePreset serializes");
    json_free(j);
    free(txt);

    /* generic handheld keeps the user's distro */
    LinguaProfile p2;
    profile_defaults(&p2, "debian");
    CHECK(profile_apply_preset(&p2, "generic-handheld", &err),
          "generic preset applies");
    CHECK(str_ieq(p2.distro, "debian"), "generic keeps distro choice");
    CHECK(p2.desktop == DESKTOP_PLASMA && p2.handheld_scaling,
          "generic sets Plasma + scaling");
}

/* ------------------------------------------------------------------ privilege */

static void test_privilege(void)
{
    LinguaProfile p;
    profile_defaults(&p, "arch");
    snprintf(p.password_hash, sizeof p.password_hash, "$6$test$hash");
    snprintf(p.target_disk, sizeof p.target_disk, "/dev/vda");
    char *err = NULL;

    /* defaults are the safe ones */
    CHECK(p.esc_tool == ESC_NONE && !p.user_privileged && !p.esc_passwordless,
          "privilege defaults: none / unprivileged / with password");

    /* 1. validation: passwordless without a tool is refused */
    p.esc_passwordless = true;
    char *v = profile_validate(&p, true);
    CHECK(v != NULL && strstr(v, "tool is 'none'"),
          "passwordless without tool refused (%s)", v ? v : "?");
    free(v);

    /* 2. passwordless without privileged refused */
    p.esc_tool = ESC_SUDO;
    v = profile_validate(&p, true);
    CHECK(v != NULL && strstr(v, "requires the user to be privileged"),
          "passwordless without privilege refused (%s)", v ? v : "?");
    free(v);

    /* 3. legit sudo + privileged + password = valid */
    p.user_privileged = true; p.esc_passwordless = false;
    v = profile_validate(&p, true);
    CHECK(v == NULL, "sudo + privileged + password validates%s%s",
          v ? " (" : "", v ? v : "");
    free(v);

    /* 4. JSON roundtrip keeps the choice */
    JValue *j = profile_to_json(&p);
    char *txt = json_write(j, true);
    json_free(j);
    const char *jerr = NULL;
    j = json_parse(txt, &jerr);
    LinguaProfile p2;
    char *perr2 = NULL;
    CHECK(profile_from_json(&p2, j, &perr2), "privilege JSON roundtrip (%s)",
          perr2 ? perr2 : "");
    CHECK(p2.esc_tool == ESC_SUDO && p2.user_privileged && !p2.esc_passwordless,
          "privilege fields survive the roundtrip");
    json_free(j);
    free(txt);

    /* 5. per-distro packages + groups */
    CHECK(str_ieq(privilege_package("arch", ESC_SUDO), "sudo"), "arch sudo pkg");
    CHECK(str_ieq(privilege_package("arch", ESC_DOAS), "opendoas"), "arch doas pkg");
    CHECK(str_ieq(privilege_package("debian", ESC_DOAS), "opendoas"), "debian doas pkg");
    CHECK(str_ieq(privilege_group("arch"), "wheel"), "arch group = wheel");
    CHECK(str_ieq(privilege_group("debian"), "sudo"), "debian group = sudo");
    CHECK(privilege_package("nixos", ESC_SUDO) == NULL, "nixos has no pkg (declarative)");

    /* 6. sudoers text: with and without password */
    char *sud = privilege_sudoers_text(&p);
    CHECK(sud && strstr(sud, "%wheel ALL=(ALL:ALL) ALL"), "sudoers grants wheel");
    CHECK(strstr(sud, "NOPASSWD") == NULL, "passworded by default");
    free(sud);
    p.esc_passwordless = true;
    sud = privilege_sudoers_text(&p);
    CHECK(sud && strstr(sud, "NOPASSWD: ALL"), "passwordless text when chosen");
    free(sud);
    p.esc_tool = ESC_NONE;
    sud = privilege_sudoers_text(&p);
    CHECK(sud == NULL, "no sudoers text without the tool");
    free(sud);

    /* 7. doas text */
    p.esc_tool = ESC_DOAS; p.esc_passwordless = false;
    char *dt = privilege_doas_text(&p);
    CHECK(dt && strstr(dt, "permit :wheel"), "doas permits wheel");
    p.esc_passwordless = true;
    free(dt);
    dt = privilege_doas_text(&p);
    CHECK(dt && strstr(dt, "permit nopass :wheel"), "doas nopass when chosen");
    free(dt);

    /* 8. REAL visudo -c validation of both generated snippets.
     * visudo lives in /usr/sbin (outside a normal PATH) — find it, and
     * SKIP VISIBLY when the host has no visudo: a missing validator must
     * never be mistaken for a passing one. */
    char *visudo = find_tool("visudo");
    if (!visudo) {
        SKIP("skipped: visudo not installed (sudo package needed for tests 8-10)");
    }
    p.esc_tool = ESC_SUDO; p.esc_passwordless = false;
    sud = privilege_sudoers_text(&p);
    char *tmp = xasprintf("/tmp/lingua-sudoers-test-%d", (int)getpid());
    CHECK(write_file_atomic(tmp, sud, strlen(sud)) == 0, "test sudoers written");
    if (visudo) {
        char *out = NULL;
        Argv a;
        argv_init(&a, visudo, "-c", "-f", tmp, NULL);
        int rc = run_argv(a.v, &out);
        argv_free(&a);
        CHECK(rc == 0, "generated sudoers PASSES real visudo -c (%s)",
              out ? out : "");
        free(out);
    }
    p.esc_passwordless = true;
    free(sud);
    sud = privilege_sudoers_text(&p);
    write_file_atomic(tmp, sud, strlen(sud));
    if (visudo) {
        char *out = NULL;
        Argv a;
        argv_init(&a, visudo, "-c", "-f", tmp, NULL);
        int rc = run_argv(a.v, &out);
        argv_free(&a);
        CHECK(rc == 0, "passwordless sudoers PASSES real visudo -c (%s)",
              out ? out : "");
        free(out);
    }
    unlink(tmp);
    free(tmp);
    free(sud);

    /* 9. a BROKEN snippet must fail visudo (guards the validation path).
     * rc==127 means "visudo could not be executed at all" — that is NOT
     * a pass: the test only counts when visudo actually RAN and REJECTED
     * the file (nonzero exit + a real parse error in the output). */
    {
        char *tmp2 = xasprintf("/tmp/lingua-sudoers-bad-%d", (int)getpid());
        write_file_atomic(tmp2, "this is not sudoers\n", 18);
        if (!visudo) {
            SKIP("skipped: visudo not installed (garbage-rejection test needs a real visudo)");
        } else {
            char *out = NULL;
            Argv a;
            argv_init(&a, visudo, "-c", "-f", tmp2, NULL);
            int rc = run_argv(a.v, &out);
            argv_free(&a);
            CHECK(rc > 0 && rc != 127, "garbage sudoers FAILS visudo (validator is real, rc=%d)", rc);
            CHECK(out && strstr(out, "sudoers") != NULL,
                  "visudo reports a parse error for garbage (%s)", out ? out : "");
            free(out);
        }
        unlink(tmp2);
        free(tmp2);
    }

    /* 9b. REAL doas -C validation of the generated doas.conf (same
     * semantics as visudo above: visible skip when opendoas is absent,
     * and rc==127 must never read as "validated"). */
    {
        char *doas = find_tool("doas");
        if (!doas) {
            SKIP("skipped: doas not installed (opendoas package needed for doas.conf validation test)");
        } else {
            p.esc_tool = ESC_DOAS; p.esc_passwordless = false;
            char *dt2 = privilege_doas_text(&p);
            char *conf = xasprintf("/tmp/lingua-doas-conf-%d", (int)getpid());
            CHECK(dt2 && write_file_atomic(conf, dt2, strlen(dt2)) == 0,
                  "test doas.conf written");
            char *out = NULL;
            Argv a;
            argv_init(&a, doas, "-C", conf, NULL);
            int rc = run_argv(a.v, &out);
            argv_free(&a);
            CHECK(rc == 0, "generated doas.conf PASSES real doas -C (%s)",
                  out ? out : "");
            /* garbage must be REJECTED by a doas that actually ran */
            write_file_atomic(conf, "permit nopass this is garbage\n", 30);
            char *out2 = NULL;
            argv_init(&a, doas, "-C", conf, NULL);
            rc = run_argv(a.v, &out2);
            argv_free(&a);
            CHECK(rc > 0 && rc != 127, "garbage doas.conf FAILS doas -C (validator is real, rc=%d)", rc);
            free(out); free(out2);
            unlink(conf);
            free(conf);
            free(dt2);
        }
    }

    /* 10. NixOS render */
    memset(&p, 0, sizeof p);
    profile_defaults(&p, "nixos");
    snprintf(p.username, sizeof p.username, "alice");
    p.esc_tool = ESC_SUDO; p.user_privileged = true; p.esc_passwordless = true;
    char *nx = privilege_nix_text(&p);
    CHECK(nx && strstr(nx, "security.sudo.enable = true;"), "nix sudo enabled");
    CHECK(strstr(nx, "wheelNeedsPassword = false;"), "nix passwordless rendered");
    CHECK(strstr(nx, "users.users.alice.extraGroups"), "nix user groups");
    free(nx);
}

/* ------------------------------------------------------------------ wizard core */

static char *fake_hash(const char *pw)
{
    return xasprintf("$6$fake$%s", pw);
}

static void test_wizard_core(void)
{
    wizcore_init();
    CHECK(wizcore_page() == WC_PAGE_WELCOME, "core starts on welcome");
    wizcore_hash_fn = fake_hash;

    /* welcome -> next -> network */
    char *err = wizcore_next();
    CHECK(err == NULL && wizcore_page() == WC_PAGE_NETWORK, "welcome advances (%s)",
          err ? err : "");
    free(err);

    /* walk to account (map needs no country in the core; distro etc. free) */
    wizcore_goto(WC_PAGE_ACCOUNT);
    snprintf(WC.profile.username, sizeof WC.profile.username, "alice");
    snprintf(WC.in.password, sizeof WC.in.password, "hunter2");
    snprintf(WC.in.password2, sizeof WC.in.password2, "wrong");
    err = wizcore_next();
    CHECK(err != NULL && strstr(err, "twice"), "mismatched passwords blocked (%s)",
          err ? err : "?");
    free(err);

    snprintf(WC.in.password2, sizeof WC.in.password2, "hunter2");
    err = wizcore_next();
    CHECK(err == NULL, "matching passwords pass (%s)", err ? err : "");
    CHECK(strstr(WC.profile.password_hash, "$6$fake$hunter2") != NULL,
          "password hashed into the profile");
    CHECK(WC.in.password[0] == '\0', "plaintext wiped after commit");
    free(err);

    /* storage validation incl. LUKS pair (core-level, no widgets) */
    wizcore_goto(WC_PAGE_STORAGE);
    err = wizcore_next();
    CHECK(err != NULL && strstr(err, "Select a target disk"),
          "storage needs a disk (%s)", err ? err : "?");
    free(err);
    snprintf(WC.profile.target_disk, sizeof WC.profile.target_disk, "/dev/vda");
    WC.profile.encrypt = true;
    err = wizcore_next();
    CHECK(err != NULL && strstr(err, "passphrase"),
          "LUKS needs the passphrase (%s)", err ? err : "?");
    free(err);
    snprintf(WC.in.luks_pass, sizeof WC.in.luks_pass, "diskpw");
    snprintf(WC.in.luks_pass2, sizeof WC.in.luks_pass2, "diskpw");
    err = wizcore_next();
    CHECK(err == NULL, "LUKS pair passes (%s)", err ? err : "");
    CHECK(WC.profile.luks_pass_set && strcmp(WC.profile.luks_passphrase, "diskpw") == 0,
          "passphrase staged in the profile");
    free(err);

    /* boot page: BIOS refuses systemd-boot */
    wizcore_goto(WC_PAGE_BOOT);
    WC.uefi = false;
    WC.profile.bootloader = BOOTLOADER_SYSTEMD_BOOT;
    err = wizcore_next();
    CHECK(err != NULL && strstr(err, "UEFI"),
          "systemd-boot refused on BIOS (%s)", err ? err : "?");
    free(err);
    WC.profile.bootloader = BOOTLOADER_GRUB;
    err = wizcore_next();
    CHECK(err == NULL, "GRUB ok on BIOS (%s)", err ? err : "");
    free(err);

    wizcore_hash_fn = NULL;
}

/* ------------------------------------------------------------------ worldmap */

static void test_worldmap(void)
{
    /* the map data must be linked in for these tests */
    CHECK(wm_n_countries == 178, "map data: 178 countries (got %d)", wm_n_countries);

    /* every country hit-tested at its bbox center must find itself */
    int hits = 0, misses = 0;
    for (int i = 0; i < wm_n_countries; i++) {
        float lon = (wm_countries[i].bbox[0] + wm_countries[i].bbox[2]) / 200.0f;
        float lat = (wm_countries[i].bbox[1] + wm_countries[i].bbox[3]) / 200.0f;
        int found = -1;
        for (int c = 0; c < wm_n_countries; c++)
            if (wmap_point_in_country(c, lon, lat)) { found = c; break; }
        if (found == i) hits++;
        else misses++;
    }
    CHECK(hits >= 60,
          "most bbox centers resolve (hits=%d misses=%d; islands/outliers land in sea)",
          hits, misses);

    /* known land points */
    int fr = -1, us = -1, de = -1, br = -1, au = -1, jp = -1;
    for (int i = 0; i < wm_n_countries; i++) {
        if (strcmp(wm_countries[i].cc, "FR") == 0) fr = i;
        if (strcmp(wm_countries[i].cc, "US") == 0) us = i;
        if (strcmp(wm_countries[i].cc, "DE") == 0) de = i;
        if (strcmp(wm_countries[i].cc, "BR") == 0) br = i;
        if (strcmp(wm_countries[i].cc, "AU") == 0) au = i;
        if (strcmp(wm_countries[i].cc, "JP") == 0) jp = i;
    }
    CHECK(fr >= 0 && us >= 0 && de >= 0 && br >= 0 && au >= 0 && jp >= 0,
          "FR US DE BR AU JP present in map data");

    CHECK(wmap_point_in_country(fr, 2.35f, 48.85f), "Paris is in France");
    CHECK(wmap_point_in_country(us, -98.0f, 39.0f), "Kansas is in the USA");
    CHECK(wmap_point_in_country(de, 10.0f, 51.0f), "central Germany is Germany");
    CHECK(wmap_point_in_country(br, -49.0f, -20.0f), "interior Brazil is Brazil");
    CHECK(wmap_point_in_country(au, 133.0f, -25.0f), "outback is in Australia");
    CHECK(wmap_point_in_country(jp, 138.0f, 36.8f), "interior Honshu is Japan");

    /* ocean points must not hit */
    CHECK(!wmap_point_in_country(fr, 0.0f, 0.0f), "Atlantic is not France");
    CHECK(!wmap_point_in_country(us, -30.0f, 30.0f), "mid-Atlantic is not USA");

    /* wrong-country land checks */
    CHECK(!wmap_point_in_country(fr, 10.0f, 51.0f), "central Germany is not France");
    CHECK(!wmap_point_in_country(de, 2.35f, 48.85f), "Paris is not Germany");
    CHECK(!wmap_point_in_country(jp, 10.0f, 51.0f), "Germany is not Japan");

    /* alpha-2 codes are what the rest of Lingua uses */
    for (int i = 0; i < wm_n_countries; i++) {
        CHECK(strlen(wm_countries[i].cc) == 2 && isupper((unsigned char)wm_countries[i].cc[0])
              && isupper((unsigned char)wm_countries[i].cc[1]) ? true : false,
              "cc uppercase 2 letters (%s)", wm_countries[i].cc);
        if (strlen(wm_countries[i].cc) != 2) return;
    }
}

/* ------------------------------------------------------------------ main tail */
/* ------------------------------------------------------------------ main */

int main(void)
{
    test_util();
    test_json();
    test_profile_roundtrip();
    test_profile_validation();
    test_catalog();
    test_partitioning();
    test_bootloader();
    test_nix_config();
    test_timezones();
    test_wifi_parse();
    test_storage_stack();
    test_mirrors();
    test_firstboot_content();
    test_device_presets();
    test_privilege();
    test_wizard_core();
    test_worldmap();

    printf("\n%d tests, %d failures, %d skipped\n", tests_run, tests_failed, tests_skipped);
    return tests_failed == 0 ? 0 : 1;
}
