/*
 * ipc.c — UNIX socket IPC helpers.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "ipc.h"
#include "lingua.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

char *ipc_read_line(int fd, bool *truncated)
{
    if (truncated) *truncated = false;
    size_t cap = 4096, len = 0;
    char *buf = xmalloc(cap);
    while (true) {
        char ch;
        ssize_t r = recv(fd, &ch, 1, 0);
        if (r <= 0) {
            if (len == 0) { free(buf); return NULL; }
            break;
        }
        if (ch == '\n') break;
        if (len + 1 >= cap) {
            if (cap >= LINGUA_IPC_MAX_LINE) {
                if (truncated) *truncated = true;
                /* drain until newline */
                continue;
            }
            cap *= 2;
            buf = xrealloc(buf, cap);
        }
        buf[len++] = ch;
    }
    buf[len] = '\0';
    if (truncated && *truncated) { free(buf); return xstrdup(""); }
    return buf;
}

bool ipc_write_line(int fd, const char *line)
{
    size_t len = strlen(line);
    size_t off = 0;
    while (off < len + 1) {
        ssize_t w = send(fd, line + off, (off == len) ? 1 : len - off, 0);
        if (w <= 0) return false;
        off += (size_t)w;
        if (off == len) {
            /* newline last */
            char nl = '\n';
            if (send(fd, &nl, 1, 0) != 1) return false;
            break;
        }
    }
    return true;
}

const char *ipc_socket_path(void)
{
    return LINGUA_SOCKET;
}
