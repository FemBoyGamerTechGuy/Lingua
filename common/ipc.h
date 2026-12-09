/*
 * ipc.h — the linguad IPC protocol: line-oriented JSON over a UNIX socket.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Model: the GUI runs UNPRIVILEGED and talks to the root backend (linguad).
 * Every request is a single-line JSON object; every reply likewise.
 *
 * Requests ({"op": "...", "id": <n>, ...}):
 *   ping                      -> {"ok":true,"version":"0.1.0"}
 *   vm_guard                  -> {"ok":true,"vm":true|false,"reason":"..."}
 *   disks_list                -> {"ok":true,"disks":[{path,model,sizeBytes,...}]}
 *   wifi_scan                 -> {"ok":true,"nets":[{ssid,signalDbm,security,open}]}
 *   wifi_connect  ssid pass?  -> {"ok":true}
 *   net_online                -> {"ok":true,"online":true|false}
 *   countries                 -> {"ok":true,"countries":[{code,name}]}
 *   zones_for     country     -> {"ok":true,"zones":["Europe/Paris",...]}
 *   distros                   -> {"ok":true,"distros":[{id,name,...}], ...}
 *   repos_for     distro      -> {"ok":true,"repos":[{id,name,desc,neededForNvidia}]}
 *   nv_choices    distro      -> {"ok":true,"choices":[{id,summary,cards,recommended}]}
 *   de_list       distro      -> {"ok":true,"desktops":[{id,name,dm}]}
 *   profile_validate <obj>    -> {"ok":true} | {"ok":false,"error":"..."}
 *   install       <profile>   -> {"ok":true,"started":true}
 *   install_status            -> {"ok":true,"running":...,"progress":...,"log":[...]}
 *   install_cancel            -> {"ok":true}
 *   profile_save  <profile>   -> {"ok":true,"path":"..."}   (writes to /tmp for user)
 *   shutdown                  -> {"ok":true}
 *
 * Events (server -> client, id 0, pushed asynchronously):
 *   {"event":"log","level":"STEP","msg":"..."}
 *   {"event":"progress","step":3,"total":12}
 */
#ifndef LINGUA_IPC_H
#define LINGUA_IPC_H

#include <stdbool.h>
#include <stddef.h>

/* One request/reply line = one JSON object. Max line guards memory. */
#define LINGUA_IPC_MAX_LINE (256 * 1024)

/* Read a full line (until '\n') from fd. Returns malloc'd string (no \n),
 * NULL on EOF/error. *truncated set when the line exceeded the max. */
char *ipc_read_line(int fd, bool *truncated);

/* Write a line + '\n'. */
bool ipc_write_line(int fd, const char *line);

/* Build a socket path (respecting XDG_RUNTIME_DIR for the user side). */
const char *ipc_socket_path(void);

#endif
