/*
 * daemon.c — the GUI's unprivileged client side of the linguad protocol.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every call maps to one op from docs/PROTOCOL.md.  The GUI never runs a
 * privileged command; everything happens through this socket.
 */
#include "wizard.h"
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

static int g_sock = -1;

const char *daemon_socket_default(void)
{
    /* --test mode daemon for development; real one on the live ISO */
    if (getenv("LINGUA_GUI_TEST")) {
        const char *t = getenv("LINGUA_GUI_TEST_SOCK");
        return t && *t ? t : "/tmp/linguad-test.sock";
    }
    return LINGUA_SOCKET;
}

bool daemon_connect(const char *socket_path)
{
    g_sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (g_sock < 0) return false;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", socket_path);
    if (connect(g_sock, (struct sockaddr *)&a, sizeof a) != 0) {
        close(g_sock);
        g_sock = -1;
        return false;
    }
    return true;
}

void daemon_disconnect(void)
{
    if (g_sock >= 0) close(g_sock);
    g_sock = -1;
}

/* sock accessor for the xui idle integration */
int wizard_socket_fd(void);
int wizard_socket_fd(void) { return g_sock; }

/* send {"op":..., "id":N, <extra json fields>} and parse the reply */
JValue *rpc(const char *op, const char *json_extra)
{
    static int id = 0;
    id++;
    char *line = NULL;
    if (json_extra && *json_extra)
        line = xasprintf("{\"op\":\"%s\",\"id\":%d,%s}", op, id, json_extra);
    else
        line = xasprintf("{\"op\":\"%s\",\"id\":%d}", op, id);
    if (!ipc_write_line(g_sock, line)) {
        free(line);
        return NULL;
    }
    free(line);
    char *resp = ipc_read_line(g_sock, NULL);
    if (!resp) return NULL;
    const char *jerr = NULL;
    JValue *j = json_parse(resp, &jerr);
    free(resp);
    return j;     /* NULL on malformed */
}

/* variant that embeds a whole JSON object as a field value */
JValue *rpc_profile(const char *op, JValue *profile)
{
    char *body = json_write(profile, false);
    /* wrap: {"op":"...","id":N,"profile":<body>} — reuse rpc() by hand */
    static int id = 0;
    id++;
    char *line = xasprintf("{\"op\":\"%s\",\"id\":%d,\"profile\":%s}", op, id, body);
    free(body);
    if (!ipc_write_line(g_sock, line)) {
        free(line);
        return NULL;
    }
    free(line);
    char *resp = ipc_read_line(g_sock, NULL);
    if (!resp) return NULL;
    const char *jerr = NULL;
    JValue *j = json_parse(resp, &jerr);
    free(resp);
    return j;
}
