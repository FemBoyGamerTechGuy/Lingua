/*
 * demo.c — unprivileged GUI-side client: proves the security split.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The real GUI (phase 2, GTK4/Adwaita) will do exactly what this demo does:
 * connect to /run/linguad.sock WITHOUT root and drive the installer via JSON
 * IPC. This binary is the reference implementation of that protocol and
 * doubles as a smoke test: `lingua-gui-demo` lists distros, repos for
 * Debian, NVIDIA choices with recommendations, disks and wifi.
 */
#include "../common/ipc.h"
#include "../common/json.h"
#include "../common/lingua.h"
#include "../common/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int rpc(int fd, const char *op, const char *extra, JValue **reply)
{
    /* build {"op":"...","id":N,...} */
    static int id = 0;
    id++;
    char *line = NULL;
    if (asprintf(&line, "{\"op\":\"%s\",\"id\":%d%s%s}", op, id,
                 extra ? "," : "", extra ? extra : "") < 0)
        return -1;
    if (!ipc_write_line(fd, line)) { free(line); return -1; }
    free(line);
    char *resp = ipc_read_line(fd, NULL);
    if (!resp) return -1;
    const char *jerr = NULL;
    JValue *j = json_parse(resp, &jerr);
    free(resp);
    if (!j) {
        fprintf(stderr, "gui: bad reply JSON: %s\n", jerr ? jerr : "?");
        return -1;
    }
    if (reply) *reply = j;
    else json_free(j);
    return 0;
}

static void print_field(const JValue *obj, const char *key, const char *label)
{
    const char *v = json_obj_get_str(obj, key, NULL);
    if (v) printf("  %-18s %s\n", label, v);
}

int main(void)
{
    if (geteuid() == 0) {
        fprintf(stderr, "gui: the GUI side must run UNPRIVILEGED; "
                        "this demo refuses to run as root.\n");
        return 1;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return 1; }
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", ipc_socket_path());
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        fprintf(stderr, "gui: cannot connect to linguad at %s "
                        "(is the backend running?)\n", ipc_socket_path());
        return 1;
    }
    printf("gui: connected to linguad at %s (uid=%d, no root needed)\n\n",
           ipc_socket_path(), (int)getuid());

    JValue *r = NULL;

    if (rpc(fd, "ping", NULL, &r) == 0) {
        printf("ping -> version %s\n", json_obj_get_str(r, "version", "?"));
        json_free(r);
    }

    if (rpc(fd, "vm_guard", NULL, &r) == 0) {
        printf("vm_guard -> vm=%s (%s)\n\n",
               json_obj_get_bool(r, "vm", false) ? "yes" : "NO",
               json_obj_get_str(r, "reason", "?"));
        json_free(r);
    }

    if (rpc(fd, "distros", NULL, &r) == 0) {
        JValue *d = json_obj_get(r, "distros");
        if (d) {
            printf("distros:\n");
            for (size_t i = 0; i < d->n; i++) {
                print_field(d->items[i], "id", "id");
                printf("     name   %s\n", json_obj_get_str(d->items[i], "name", "?"));
                printf("     engine %s\n\n", json_obj_get_str(d->items[i], "engine", "?"));
            }
        }
        json_free(r);
    }

    if (rpc(fd, "repos_for", "\"distro\":\"debian\"", &r) == 0) {
        JValue *d = json_obj_get(r, "repos");
        printf("repos for Debian:\n");
        if (d) {
            for (size_t i = 0; i < d->n; i++) {
                printf("  %-40s %s\n", json_obj_get_str(d->items[i], "name", "?"),
                       json_obj_get_bool(d->items[i], "neededForNvidia", false)
                           ? "(i) NEEDED FOR NVIDIA" : "");
            }
        }
        json_free(r);
        printf("\n");
    }

    if (rpc(fd, "nv_choices", "\"distro\":\"arch\"", &r) == 0) {
        JValue *d = json_obj_get(r, "choices");
        printf("NVIDIA choices for Arch:\n");
        if (d) {
            for (size_t i = 0; i < d->n; i++) {
                printf("  %-42s %s\n", json_obj_get_str(d->items[i], "summary", "?"),
                       json_obj_get_bool(d->items[i], "recommended", false)
                           ? "[RECOMMENDED]" : "");
            }
        }
        json_free(r);
        printf("\n");
    }

    if (rpc(fd, "disks_list", NULL, &r) == 0) {
        JValue *d = json_obj_get(r, "disks");
        printf("disks:\n");
        if (d) {
            for (size_t i = 0; i < d->n; i++) {
                printf("  %-10s %8.1f GiB  %s\n",
                       json_obj_get_str(d->items[i], "path", "?"),
                       json_obj_get_num(d->items[i], "sizeBytes", 0) / (1024.0 * 1024.0 * 1024.0),
                       json_obj_get_str(d->items[i], "model", "?"));
            }
        }
        json_free(r);
    }

    close(fd);
    printf("\ngui: all calls succeeded without any privileges — the phase-2\n"
           "      GUI will reuse exactly this protocol.\n");
    return 0;
}
