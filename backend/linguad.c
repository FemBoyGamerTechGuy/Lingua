/*
 * linguad.c — the privileged root backend daemon.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Started by the live ISO as root. The GUI (unprivileged) connects to
 * /run/linguad.sock and drives the installer through the IPC protocol.
 * The CLI (lingua) uses the same socket when it lacks root.
 *
 * Security model:
 *   - socket at /run/linguad.sock, mode 0666 (live ISO: single user machine)
 *   - no shell() of client-supplied strings: commands are argv arrays built
 *     from validated profile data
 *   - VM guard checked BEFORE any destructive op, per install
 */
#include "../common/ipc.h"
#include "../common/json.h"
#include "../common/lingua.h"
#include "../common/log.h"
#include "../common/proc.h"
#include "../common/sysinfo.h"
#include "../common/util.h"
#include "bootloader.h"
#include "catalog.h"
#include "disks.h"
#include "engines/engines.h"
#include "install.h"
#include "locale.h"
#include "mirrors.h"
#include "net.h"
#include "profile.h"

#include <errno.h>
#include <grp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

/* ------------------------------------------------------------ install job */

typedef enum { JOB_IDLE = 0, JOB_RUNNING, JOB_DONE, JOB_FAILED } JobState;

typedef struct {
    JobState     state;
    pid_t        pid;
    char        *profile_path;    /* temp file the child reads */
    char        *log_tail[64];   /* rolling tail for install_status */
    size_t       log_n;
    char        *error;
} Job;

static Job job = { .state = JOB_IDLE };

/* --test mode: unprivileged socket, simulated installs (see main()) */
static bool g_test_mode;

/* log sink that records the tail + state transitions */
static void job_log_sink(LogLevel lvl, const char *msg, void *ud)
{
    Job *j = ud;
    (void)lvl;
    if (!j || !msg || !*msg) return;
    /* rolling buffer */
    if (j->log_n == 64) {
        free(j->log_tail[0]);
        memmove(j->log_tail, j->log_tail + 1, sizeof(char *) * 63);
        j->log_tail[63] = xstrdup(msg);
    } else {
        j->log_tail[j->log_n++] = xstrdup(msg);
    }
}

static void job_log_clear(Job *j)
{
    for (size_t i = 0; i < j->log_n; i++) free(j->log_tail[i]);
    for (size_t i = 0; i < 64; i++) j->log_tail[i] = NULL;
    j->log_n = 0;
}

/* child process: run the install and exit 0/1 */
static void job_child(const char *profile_path)
{
    char *err = NULL;
    LinguaProfile p;
    if (!profile_load_file(&p, profile_path, &err)) {
        fprintf(stderr, "linguad: profile error: %s\n", err ? err : "?");
        _exit(2);
    }
    free(err);
    err = NULL;
    if (!install_execute(&p, &err)) {
        fprintf(stderr, "linguad: install failed: %s\n", err ? err : "?");
        _exit(1);
    }
    _exit(0);
}

/* ------------------------------------------------------------- helpers */

static JValue *reply_ok(void)
{
    JValue *r = json_new_object();
    json_obj_set_bool(r, "ok", true);
    return r;
}

static JValue *reply_err(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static JValue *reply_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *msg = NULL;
    if (vasprintf(&msg, fmt, ap) < 0) { va_end(ap); msg = xstrdup("error"); }
    va_end(ap);
    JValue *r = json_new_object();
    json_obj_set_bool(r, "ok", false);
    json_obj_set_str(r, "error", msg);
    free(msg);
    return r;
}

static JValue *op_disks_list(void)
{
    JValue *r = reply_ok();
    if (g_test_mode) {
        /* simulated hardware so the GUI is fully drivable in dev/CI */
        JValue *arr = json_new_array();
        static const struct { const char *p; const char *m; unsigned long long sz; } sim[] = {
            { "/dev/vda", "QEMU Virtual HDD (simulated)", 40ULL * 1024 * 1024 * 1024 },
            { "/dev/vdb", "QEMU Virtual CD-ROM (simulated installer medium)", 900ULL * 1024 * 1024 },
        };
        for (size_t i = 0; i < sizeof sim / sizeof sim[0]; i++) {
            JValue *o = json_new_object();
            json_obj_set_str(o, "path", sim[i].p);
            json_obj_set_str(o, "model", sim[i].m);
            json_obj_set_num(o, "sizeBytes", (double)sim[i].sz);
            json_obj_set_bool(o, "removable", i == 1);
            json_obj_set_bool(o, "isInstallerMedium", i == 1);
            json_arr_push(arr, o);
        }
        json_obj_set(r, "disks", arr);
        return r;
    }
    DiskList dl;
    disks_scan(&dl);
    JValue *arr = json_new_array();
    for (size_t i = 0; i < dl.n; i++) {
        const Disk *d = &dl.disks[i];
        JValue *o = json_new_object();
        json_obj_set_str(o, "path", d->path);
        json_obj_set_str(o, "model", d->model);
        json_obj_set_num(o, "sizeBytes", (double)d->size_bytes);
        json_obj_set_bool(o, "removable", d->removable);
        json_obj_set_bool(o, "isInstallerMedium", d->is_installer_medium);
        json_arr_push(arr, o);
    }
    json_obj_set(r, "disks", arr);
    return r;
}

static JValue *op_wifi_scan(void)
{
    WifiList wl;
    char detail[256] = "";
    if (!net_wifi_scan(&wl, detail, sizeof detail))
        return reply_err("wifi scan failed: %s", detail);
    JValue *r = reply_ok();
    JValue *arr = json_new_array();
    for (size_t i = 0; i < wl.n; i++) {
        JValue *o = json_new_object();
        json_obj_set_str(o, "ssid", wl.nets[i].ssid);
        json_obj_set_num(o, "signalDbm", wl.nets[i].signal_dbm);
        json_obj_set_str(o, "security", wl.nets[i].security);
        json_obj_set_bool(o, "open", wl.nets[i].open);
        json_arr_push(arr, o);
    }
    json_obj_set(r, "nets", arr);
    return r;
}

static JValue *op_countries(void)
{
    CountryList cl;
    if (!countries_load(&cl, LINGUA_ISO3166_PATH))
        return reply_err("cannot load country data");
    JValue *r = reply_ok();
    JValue *arr = json_new_array();
    for (size_t i = 0; i < cl.n; i++) {
        JValue *o = json_new_object();
        json_obj_set_str(o, "code", cl.countries[i].code);
        json_obj_set_str(o, "name", cl.countries[i].name);
        json_arr_push(arr, o);
    }
    json_obj_set(r, "countries", arr);
    return r;
}

static JValue *op_zones_for(const char *country)
{
    ZoneSet zs;
    if (!zones_for_country(country, &zs, LINGUA_ZONE1970_PATH))
        return reply_err("no zones for country %s", country);
    JValue *r = reply_ok();
    JValue *arr = json_new_array();
    for (size_t i = 0; i < zs.n; i++)
        json_arr_push(arr, json_new_string(zs.zones[i]));
    json_obj_set(r, "zones", arr);
    return r;
}

static JValue *op_distros(void)
{
    JValue *r = reply_ok();
    size_t n = 0;
    const DistroInfo **all = catalog_all(&n);
    JValue *arr = json_new_array();
    for (size_t i = 0; i < n; i++) {
        const DistroInfo *d = all[i];
        JValue *o = json_new_object();
        json_obj_set_str(o, "id", d->id);
        json_obj_set_str(o, "name", d->name);
        json_obj_set_str(o, "family", d->family);
        json_obj_set_str(o, "engine", d->engine);
        JValue *rels = json_new_array();
        for (size_t j = 0; d->releases[j]; j++)
            json_arr_push(rels, json_new_string(d->releases[j]));
        json_obj_set(o, "releases", rels);
        json_obj_set_num(o, "minDiskMiB", (double)d->min_disk_mib);
        json_obj_set_bool(o, "supportsBios", d->supports_bios);
        json_arr_push(arr, o);
    }
    json_obj_set(r, "distros", arr);
    json_obj_set_bool(r, "uefi", sys_is_uefi());
    json_obj_set_bool(r, "isVm", vm_guard_check(NULL) != VMGUARD_BARE_METAL);
    return r;
}

static JValue *op_repos_for(const char *distro)
{
    size_t n = 0;
    const RepoToggle *t = catalog_repos_for(distro, &n);
    if (!t) return reply_err("unknown distro '%s'", distro);
    JValue *r = reply_ok();
    JValue *arr = json_new_array();
    for (size_t i = 0; i < n; i++) {
        JValue *o = json_new_object();
        json_obj_set_str(o, "id", t[i].id);
        json_obj_set_str(o, "name", t[i].name);
        json_obj_set_str(o, "desc", t[i].desc);
        json_obj_set_bool(o, "neededForNvidia", t[i].needed_for_nvidia);
        json_obj_set_bool(o, "defaultOn", t[i].default_on);
        json_arr_push(arr, o);
    }
    json_obj_set(r, "repos", arr);
    return r;
}

static JValue *op_nv_choices(const char *distro)
{
    size_t n = 0;
    const NvChoice *t = catalog_nv_choices(distro, &n);
    if (!t) return reply_err("unknown distro '%s'", distro);
    NvDriver rec = catalog_nv_recommended(distro);
    JValue *r = reply_ok();
    JValue *arr = json_new_array();
    for (size_t i = 0; i < n; i++) {
        JValue *o = json_new_object();
        json_obj_set_str(o, "driver", nv_driver_str(t[i].driver));
        json_obj_set_str(o, "summary", t[i].summary);
        json_obj_set_str(o, "cards", t[i].cards);
        json_obj_set_bool(o, "recommended", t[i].driver == rec);
        json_arr_push(arr, o);
    }
    json_obj_set(r, "choices", arr);
    /* explanation texts for the info panels */
    JValue *exps = json_new_object();
    for (size_t i = 0; i < n; i++) {
        char *e = catalog_nv_explain(t[i].driver, distro);
        json_obj_set_str(exps, nv_driver_str(t[i].driver), e);
        free(e);
    }
    json_obj_set(r, "explain", exps);
    return r;
}

static JValue *op_de_list(const char *distro)
{
    static const DesktopId ids[] = {
        DESKTOP_NONE, DESKTOP_GNOME, DESKTOP_PLASMA, DESKTOP_XFCE, DESKTOP_LXQT,
        DESKTOP_CINNAMON, DESKTOP_MATE, DESKTOP_BUDGIE, DESKTOP_HYPRLAND,
        DESKTOP_SWAY, DESKTOP_I3,
    };
    JValue *r = reply_ok();
    JValue *arr = json_new_array();
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        const DeChoice *de = catalog_de_for(distro, ids[i]);
        if (!de) continue;   /* distro doesn't offer it */
        JValue *o = json_new_object();
        json_obj_set_str(o, "id", desktop_str(ids[i]));
        json_obj_set_str(o, "name", desktop_human(ids[i]));
        json_obj_set_str(o, "displayManager", de->display_manager);
        json_arr_push(arr, o);
    }
    json_obj_set(r, "desktops", arr);
    return r;
}

/* dispatch one request; caller frees the returned reply object */
static JValue *dispatch(const JValue *req)
{
    const char *op = json_obj_get_str(req, "op", "");
    long id = (long)json_obj_get_num(req, "id", 0);

    if (str_ieq(op, "ping")) {
        JValue *r = reply_ok();
        json_obj_set_str(r, "version", LINGUA_VERSION);
        json_obj_set_num(r, "id", (double)id);
        return r;
    }
    if (str_ieq(op, "vm_guard")) {
        char *why = NULL;
        VmGuardResult res = vm_guard_check(&why);
        JValue *r = reply_ok();
        json_obj_set_bool(r, "vm", res == VMGUARD_VM);
        json_obj_set_bool(r, "overridden", res == VMGUARD_OVERRIDDEN);
        json_obj_set_str(r, "reason", why ? why : "");
        free(why);
        return r;
    }
    if (str_ieq(op, "disks_list"))    return op_disks_list();
    if (str_ieq(op, "wifi_scan"))     return op_wifi_scan();
    if (str_ieq(op, "net_online")) {
        JValue *r = reply_ok();
        json_obj_set_bool(r, "online", net_online());
        return r;
    }
    if (str_ieq(op, "wifi_connect")) {
        const char *ssid = json_obj_get_str(req, "ssid", "");
        const char *pass = json_obj_get_str(req, "password", NULL);
        bool hidden = json_obj_get_bool(req, "hidden", false);
        if (!ssid || !*ssid) return reply_err("missing ssid");
        char *err = NULL;
        if (!net_wifi_connect(ssid, pass, hidden, &err))
            return reply_err("wifi connect failed: %s", err ? err : "?");
        return reply_ok();
    }
    if (str_ieq(op, "countries"))     return op_countries();
    if (str_ieq(op, "zones_for"))     return op_zones_for(json_obj_get_str(req, "country", ""));
    if (str_ieq(op, "distros"))       return op_distros();
    if (str_ieq(op, "repos_for"))     return op_repos_for(json_obj_get_str(req, "distro", ""));
    if (str_ieq(op, "nv_choices"))    return op_nv_choices(json_obj_get_str(req, "distro", ""));
    if (str_ieq(op, "de_list"))       return op_de_list(json_obj_get_str(req, "distro", ""));

    if (str_ieq(op, "profile_validate")) {
        const JValue *pj = json_obj_get(req, "profile");
        LinguaProfile p;
        char *err = NULL;
        if (!pj || !profile_from_json(&p, pj, &err))
            return reply_err("bad profile: %s", err ? err : "?");
        char *verr = profile_validate(&p, sys_is_uefi());
        if (verr) {
            JValue *r = reply_err("%s", verr);
            free(verr);
            return r;
        }
        return reply_ok();
    }

    if (str_ieq(op, "install")) {
        if (job.state == JOB_RUNNING)
            return reply_err("an install is already running");
        const JValue *pj = json_obj_get(req, "profile");
        LinguaProfile p;
        char *err = NULL;
        if (!pj || !profile_from_json(&p, pj, &err))
            return reply_err("bad profile: %s", err ? err : "?");
        char *verr = profile_validate(&p, sys_is_uefi());
        if (verr) {
            JValue *r = reply_err("%s", verr);
            free(verr);
            return r;
        }

        /* TEST MODE: simulate the install so the GUI's progress page can be
         * exercised without root, disks or a network.  The fake steps mirror
         * the real orchestrator's order. */
        if (g_test_mode) {
            job_log_clear(&job);
            free(job.error);
            job.error = NULL;
            if (getenv("LINGUA_SIM") && str_ieq(getenv("LINGUA_SIM"), "fail")) {
                job.state = JOB_FAILED;
                job.error = xasprintf("simulated failure (LINGUA_SIM=fail)");
                job_log_sink(LOG_ERROR, job.error, &job);
            } else {
                static const char *steps[] = {
                    "Checking virtual machine environment",
                    "Connecting to network mirrors",
                    "Partitioning target disk",
                    "Formatting filesystems",
                    "Bootstrapping base system",
                    "Configuring repositories",
                    "Installing kernel and firmware",
                    "Installing NVIDIA driver",
                    "Installing desktop environment",
                    "Configuring locale and timezone",
                    "Creating user account",
                    "Installing bootloader",
                    "Generating fstab and finalizing",
                    "Syncing and unmounting",
                };
                log_progress_set_total((int)(sizeof steps / sizeof steps[0]));
                for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
                    log_progress_next();
                    job_log_sink(LOG_STEP, steps[i], &job);
                }
                job.state = JOB_DONE;
            }
            JValue *r = reply_ok();
            json_obj_set_bool(r, "started", true);
            json_obj_set_bool(r, "simulated", true);
            return r;
        }

        /* persist to a temp profile for the child */
        char *pp = xasprintf("/run/lingua-job.%d.json", (int)getpid());
        if (!profile_save_file(&p, pp, &err)) {
            free(pp);
            return reply_err("cannot persist profile: %s", err ? err : "?");
        }
        job_log_clear(&job);
        free(job.profile_path);
        job.profile_path = xstrdup(pp);
        free(pp);
        job.pid = fork();
        if (job.pid < 0) return reply_err("fork failed");
        if (job.pid == 0) {
            /* child: run install with the log sink writing our tail buffer */
            log_set_sink(job_log_sink, &job);
            job_child(job.profile_path);
            /* never returns */
        }
        job.state = JOB_RUNNING;
        JValue *r = reply_ok();
        json_obj_set_bool(r, "started", true);
        return r;
    }

    if (str_ieq(op, "install_status")) {
        /* reap if finished */
        if (job.state == JOB_RUNNING) {
            int st = 0;
            pid_t w = waitpid(job.pid, &st, WNOHANG);
            if (w == job.pid) {
                job.state = (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? JOB_DONE : JOB_FAILED;
                if (job.state == JOB_FAILED)
                    job.error = xasprintf("install process exited with status %d",
                                           WIFEXITED(st) ? WEXITSTATUS(st) : -1);
            }
        }
        JValue *r = reply_ok();
        const char *st_s = job.state == JOB_IDLE ? "idle" :
                           job.state == JOB_RUNNING ? "running" :
                           job.state == JOB_DONE ? "done" : "failed";
        json_obj_set_str(r, "state", st_s);
        json_obj_set_num(r, "step", log_progress_current());
        json_obj_set_num(r, "total", log_progress_total());
        JValue *lg = json_new_array();
        for (size_t i = 0; i < job.log_n; i++)
            json_arr_push(lg, json_new_string(job.log_tail[i]));
        json_obj_set(r, "log", lg);
        if (job.error) json_obj_set_str(r, "error", job.error);
        return r;
    }

    if (str_ieq(op, "install_cancel")) {
        if (job.state != JOB_RUNNING) return reply_ok();
        kill(job.pid, SIGTERM);
        JValue *r = reply_ok();
        json_obj_set_bool(r, "cancelled", true);
        return r;
    }

    if (str_ieq(op, "profile_save")) {
        /* GUI exports the profile: write to /tmp (world-writable) with 0644 */
        const JValue *pj = json_obj_get(req, "profile");
        LinguaProfile p;
        char *err = NULL;
        if (!pj || !profile_from_json(&p, pj, &err))
            return reply_err("bad profile: %s", err ? err : "?");
        const char *name = json_obj_get_str(req, "filename", "lingua-profile.json");
        char *path = xasprintf("/tmp/%s", name);
        if (strchr(name, '/')) { free(path); return reply_err("bad filename"); }
        if (!profile_save_file(&p, path, &err)) {
            free(path);
            return reply_err("save failed: %s", err ? err : "?");
        }
        chmod(path, 0644);
        JValue *r = reply_ok();
        json_obj_set_str(r, "path", path);
        free(path);
        return r;
    }

    if (str_ieq(op, "shutdown")) {
        JValue *r = reply_ok();
        json_obj_set_bool(r, "bye", true);
        /* handled by caller via the "shutdown" flag */
        return r;
    }

    if (str_ieq(op, "mirrors_test") && g_test_mode) {
        /* CI/dev: fake but stable ranking so the GUI page is drivable */
        const char *distro = json_obj_get_str(req, "distro", "debian");
        size_t n = 0;
        const char *const *cands = mirrors_candidates(distro, &n);
        JValue *r = reply_ok();
        JValue *arr = json_new_array();
        for (size_t i = 0; i < n && i < 12; i++) {
            JValue *m = json_new_object();
            json_obj_set_str(m, "url", cands[i]);
            json_obj_set_num(m, "latencyMs", 40.0 + 37.0 * (double)i);
            json_obj_set_bool(m, "fromCache", false);
            json_arr_push(arr, m);
        }
        json_obj_set(r, "mirrors", arr);
        return r;
    }
    if (str_ieq(op, "mirrors_test")) {
        const char *distro = json_obj_get_str(req, "distro", "debian");
        MirrorRanking rk;
        char *merr = NULL;
        if (!mirrors_speed_test(distro, sys_arch(), &rk, &merr))
            return reply_err("%s", merr ? merr : "mirror probe failed");
        JValue *r = reply_ok();
        JValue *arr = json_new_array();
        for (size_t i = 0; i < rk.n; i++) {
            JValue *m = json_new_object();
            json_obj_set_str(m, "url", rk.items[i].url);
            json_obj_set_num(m, "latencyMs", rk.items[i].latency_ms);
            json_obj_set_bool(m, "fromCache", rk.items[i].from_cache);
            json_arr_push(arr, m);
        }
        json_obj_set(r, "mirrors", arr);
        return r;
    }

    if (str_ieq(op, "hash_password")) {
        /* GUI-side hashing so plaintext passwords never leave the entry
         * field: the backend returns a SHA-512 crypt hash. */
        const char *pw = json_obj_get_str(req, "password", NULL);
        if (!pw) return reply_err("missing password");
        char *hash = password_hash(pw);
        if (!hash) return reply_err("crypt(3) failed");
        JValue *r = reply_ok();
        json_obj_set_str(r, "hash", hash);
        return r;
    }

    return reply_err("unknown op '%s'", op);
}

/* ------------------------------------------------------------------ main */

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

/* --test mode: run WITHOUT root, bind /tmp/linguad-test.sock, refuse real
 * installs and instead simulate progress (LINGUA_SIM).  This is how the GUI
 * is developed and smoke-tested on any machine, including CI. */
int main(int argc, char **argv)
{
    const char *sock_path = LINGUA_SOCKET;
    const char *sock_group = NULL;   /* NULL = world (live ISO default) */
    bool foreground = true;
    for (int i = 1; i < argc; i++) {
        if (str_ieq(argv[i], "-d") || str_ieq(argv[i], "--daemonize"))
            foreground = false;
        else if (str_ieq(argv[i], "--test")) {
            g_test_mode = true;
            sock_path = "/tmp/linguad-test.sock";
        } else if (str_ieq(argv[i], "--socket-group") && i + 1 < argc) {
            sock_group = argv[++i];
        } else if (str_ieq(argv[i], "-h") || str_ieq(argv[i], "--help")) {
            printf("usage: linguad [--daemonize] [--test] [--socket-group GROUP]\n"
                   "  --test            unprivileged mode on /tmp/linguad-test.sock;\n"
                   "                    installs are simulated, never executed\n"
                   "  --socket-group G  restrict the socket to a group (0660 root:G)\n"
                   "                    instead of the live-ISO default 0666 — use on\n"
                   "                    multi-user hosts\n");
            return 0;
        }
    }

    if (geteuid() != 0 && !g_test_mode) {
        fprintf(stderr, "linguad: must run as root (the GUI talks to it unprivileged).\n"
                        "        For GUI development without root use: linguad --test\n");
        return 1;
    }
    if (g_test_mode)
        LOG_INF("TEST MODE: unprivileged socket %s, installs are simulated", sock_path);

    /* log file for post-mortem debugging */
    mkdir_p(LINGUA_LOGDIR);
    char *logpath = xasprintf("%s/linguad.log", LINGUA_LOGDIR);
    log_init(logpath);
    free(logpath);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGCHLD, SIG_DFL);

    unlink(sock_path);
    int sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock < 0) { perror("socket"); return 1; }

    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", sock_path);
    if (bind(sock, (struct sockaddr *)&addr, sizeof addr) != 0) {
        perror("bind");
        fprintf(stderr, "linguad: could not bind %s\n", sock_path);
        return 1;
    }
    if (sock_group) {
        /* multi-user host: 0660 root:GROUP so only the operator group can
         * talk to the daemon (see docs/SECURITY.md).  Group must exist;
         * ownership change requires root — refused otherwise (except in
         * --test mode, where the mode + lookup are still exercised). */
        errno = 0;
        struct group *gr = getgrnam(sock_group);
        if (!gr) {
            fprintf(stderr, "linguad: --socket-group: unknown group '%s'%s\n",
                    sock_group, errno ? strerror(errno) : "");
            unlink(sock_path);
            return 1;
        }
        if (g_test_mode) {
            chmod(sock_path, 0660);
            LOG_INF("TEST MODE: socket mode 0660 for group %s "
                    "(no ownership change without root)", sock_group);
        } else if (chown(sock_path, 0, gr->gr_gid) != 0) {
            perror("linguad: chown socket");
            unlink(sock_path);
            return 1;
        } else {
            chmod(sock_path, 0660);
            LOG_INF("socket restricted to group %s (gid %d, mode 0660)",
                    sock_group, (int)gr->gr_gid);
        }
    } else {
        chmod(sock_path, 0666);   /* live ISO: single-operator machine */
    }
    listen(sock, 16);

    /* pidfile (skip in test mode: /run may not be writable) */
    if (!g_test_mode) {
        FILE *pf = fopen(LINGUA_PIDFILE, "w");
        if (pf) { fprintf(pf, "%d\n", (int)getpid()); fclose(pf); }
    }

    LOG_INF("linguad %s ready (kernel %s ISO, socket %s%s)",
            LINGUA_VERSION, LINGUA_KERNEL_VER, sock_path,
            g_test_mode ? " [TEST]" : "");

    if (!foreground) {
        pid_t pid = fork();
        if (pid > 0) _exit(0);
        if (pid < 0) { perror("fork"); return 1; }
        setsid();
    }

    /* single-connection-at-a-time loop (GUI reconnects freely) */
    while (!g_stop) {
        struct sockaddr_un cli = { .sun_family = AF_UNIX };
        socklen_t clen = sizeof cli;
        int fd = accept(sock, (struct sockaddr *)&cli, &clen);
        if (fd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        bool client_shutdown = false;
        while (true) {
            bool trunc = false;
            char *line = ipc_read_line(fd, &trunc);
            if (!line) break;
            if (trunc || !*line) { free(line); continue; }
            const char *jerr = NULL;
            JValue *req = json_parse(line, &jerr);
            free(line);
            if (!req) {
                JValue *r = reply_err("bad JSON: %s", jerr ? jerr : "?");
                char *out = json_write(r, false);
                ipc_write_line(fd, out);
                free(out);
                json_free(r);
                continue;
            }
            if (str_ieq(json_obj_get_str(req, "op", ""), "shutdown"))
                client_shutdown = true;
            JValue *rep = dispatch(req);
            json_free(req);
            char *out = json_write(rep, false);
            ipc_write_line(fd, out);
            free(out);
            json_free(rep);
            if (client_shutdown) break;
        }
        close(fd);
        if (client_shutdown) break;
    }

    unlink(sock_path);
    if (!g_test_mode) unlink(LINGUA_PIDFILE);
    LOG_INF("linguad stopped");
    log_close();
    return 0;
}
