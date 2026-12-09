# Lingua — linguad IPC protocol (v1)

The GUI is unprivileged and talks to the root backend (`linguad`) over
`/run/linguad.sock` (mode 0666 on the live ISO — single-operator machine).
Wire format: **one JSON object per line** in each direction. Max line
256 KiB.

Every request carries an `"id"`; every reply is a JSON object. `"ok":false`
always comes with a human-readable `"error"` string suitable for showing in
the GUI verbatim.

`bin/lingua-gui-demo` is the reference client — the phase-2 GUI reuses
exactly these calls.

## Requests

| op | fields | reply |
|---|---|---|
| `ping` | — | `version` |
| `vm_guard` | — | `vm` (bool), `overridden` (bool), `reason` |
| `disks_list` | — | `disks: [{path, model, sizeBytes, removable, isInstallerMedium}]` |
| `wifi_scan` | — | `nets: [{ssid, signalDbm, security, open}]` (sorted strongest-first) |
| `wifi_connect` | `ssid`, `password?`, `hidden?` | — |
| `net_online` | — | `online` |
| `mirrors_test` | `distro` | `mirrors: [{url, latencyMs, fromCache}]` ranked best-first (test mode: simulated stable values) |
| `countries` | — | `countries: [{code, name}]` (for the map page) |
| `zones_for` | `country` | `zones: ["Europe/Paris", …]` |
| `distros` | — | `distros: [{id,name,family,engine,releases,minDiskMiB,supportsBios}]`, `uefi`, `isVm` |
| `repos_for` | `distro` | `repos: [{id,name,desc,neededForNvidia,defaultOn}]` — distro-aware, only that distro's toggles |
| `nv_choices` | `distro` | `choices: [{driver,summary,cards,recommended}]`, `explain: {driver → long text}` |
| `de_list` | `distro` | `desktops: [{id,name,displayManager}]` — only what the distro offers |
| `profile_validate` | `profile` | — (or `error` with the rule violated) |
| `hash_password` | `password` | `hash` — SHA-512 crypt(3); lets the GUI keep plaintext out of the profile |
| `install` | `profile` | `started: true` (test mode: `simulated: true`) — the profile may carry the LUKS passphrase in `storage.luksPass` **over this socket only**; it is never written to any file |
| `profile_save` | `profile`, `filename` | `path` — the saved file contains everything EXCEPT `storage.luksPass` |
| `install_status` | — | `state: idle/running/done/failed`, `step`, `total`, `log: [...]`, `error?` |
| `install_cancel` | — | `cancelled` |
| `profile_save` | `profile`, `filename` | `path` (written under /tmp for the unprivileged user) |
| `shutdown` | — | `bye` |

## Examples

```
→ {"op":"ping","id":1}
← {"ok":true,"version":"0.1.0","id":1}

→ {"op":"repos_for","distro":"fedora","id":2}
← {"ok":true,"repos":[
     {"id":"nonfree","name":"RPM Fusion (free + nonfree)",
      "desc":"…","neededForNvidia":true,"defaultOn":false},
     …
   ]}

→ {"op":"install","id":3,"profile":{ …full profile… }}
← {"ok":true,"started":true}

→ {"op":"install_status","id":4}
← {"ok":true,"state":"running","step":3,"total":0,
   "log":["Bootstrapping Arch Linux (pacstrap)","…"]}
```

## Socket modes

Default is 0666 (live ISO, single operator). Multi-user hosts:

```
linguad --socket-group installers   # root:installers, mode 0660
```

Unknown group → startup error. The GUI user must be a member of the group.

## Test mode (`linguad --test`)

For GUI development, CI and the smoke test — runs **without root** on
`/tmp/linguad-test.sock`:

* `disks_list` returns two simulated QEMU drives (one flagged installer medium)
* `install` never executes anything: it walks a fake 14-step progress
  matching the real orchestrator order; set `LINGUA_SIM=fail` in the
  daemon's environment to get an instant failure with an error (tests the
  error paths in the frontend)
* `hash_password` and all read-only ops are real
* the socket path is overridable: `LINGUA_GUI_TEST_SOCK=/x`

## GUI flow (phase 2 is built; this is what it implements)

1. `ping` → show version; `vm_guard` → big red banner if `vm` is false.
2. `distros` → distro picker; store `uefi` to filter bootloader choices.
3. `net_online` / `wifi_scan` / `wifi_connect` → network page.
4. `countries` + `zones_for` → map page: pick the country you live in,
   zone list follows; default is the most populous zone.
5. `repos_for` → checkboxes with the (i) info popovers (`desc`), NVIDIA
   marker when `neededForNvidia`.
6. `nv_choices` → radio list, `[RECOMMENDED]` badge on `recommended`,
   info panel from `explain`.
7. `de_list` → desktop cards with `displayManager`.
8. `disks_list` → disk cards (hide `isInstallerMedium`), partitioning mode
   selector (guided/semi/manual).
9. Build the profile client-side; `profile_validate` on every page turn;
   `install` on confirm; poll `install_status` and render `log`.
10. `profile_save` → export to a USB-stick-visible path for reuse.

## Design invariants

* The GUI never runs a command; every capability exists as an op.
* Validation happens in the backend (`profile_validate` + again inside
  `install`), so a malicious/buggy client cannot bypass a rule.
* Password fields arrive already hashed (the GUI asks with a password
  entry and hashes via the backend-free `crypt()` the CLI uses; phase 2 may
  add a `hash_password` op — the wire stays hash-only).
* One connection at a time; the GUI reconnects freely (daemon loop accepts
  again after a disconnect).
