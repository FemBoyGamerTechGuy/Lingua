# Lingua — security model

An installer is a root daemon that wipes disks. Treat every input as hostile.

## Privilege separation

* **`linguad` (root)**: the only process that touches disks, mounts, chroots
  or runs package managers. Started by the live ISO.
* **GUI (unprivileged)**: renders choices, talks to `linguad` over
  `/run/linguad.sock`. It has *no* filesystem access to block devices and no
  way to run commands; every capability it needs is a named IPC op
  (docs/PROTOCOL.md). The same protocol is validated again inside `install`,
  so a hostile client cannot bypass validation by crafting its own JSON.
* **CLI**: runs the wizard as root directly (advanced users), or as a client
  of the daemon when not root (`lingua client`).

## VM guard (phase 1 hard stop)

`vm_guard_check()` runs **before** any write in every install path
(CLI wizard, `lingua apply`, daemon `install` op). It refuses (exit 3) when
none of these prove virtualization:

1. `systemd-detect-virt --vm`
2. DMI vendor/product strings (QEMU, KVM, VMware, VirtualBox, Xen, Hyper-V,
   Parallels, bhyve, cloud platforms)
3. the `hypervisor` CPU flag

`LINGUA_UNSAFE=1` is the explicit developer override: it converts the refusal
into a logged warning. The override exists so the project can eventually be
tested on real hardware; it is never set on the ISO by default.

Additional preflight refusals (before any disk write):

* target is the installer's own boot medium
* target smaller than the distro minimum
* no internet (network installs only)
* profile fails validation (bootloader/firmware mismatch, missing ESP, bad
  NVIDIA/repo combos, malformed layout, ...)

## Command execution

* The backend **never interpolates user data into a shell**. All commands are
  `argv` arrays (`common/proc.c` `run_argv`) passed to `execvp`. Strings like
  SSIDs, usernames or hostnames cannot become shell metacharacters.
* The two shell redirects that exist (`sfdisk < script`, generated mount
  helper) consume files the installer itself generated, never client text.
* chroot helpers bind only the standard `/dev /proc /sys /run`.

## Secrets

* Passwords are read with no-echo TTY reads (CLI) and hashed with SHA-512
  `crypt(3)` immediately; plaintext never hits disk or the wire.
* Profiles store only hashes (`password`, `rootPassword`). NixOS installs
  get `initialHashedPassword`, never `initialPassword`.
* wpa_supplicant configs (containing the Wi-Fi PSK) are written 0600 under
  `/run` (tmpfs) and wiped after use; the PSK buffer is `memset` before free.
* Logs record package names and steps, never secrets.

## Profile trust

A profile file is *data*, but it drives privileged operations, so it is
validated on every load path — including inside the daemon after the client
sent it (the client's own validation is never trusted). Unknown distros,
impossible layouts, EFI-only bootloaders on BIOS firmware and
NVIDIA-without-nonfree are all rejected before the first `sfdisk`.

## Privilege escalation (phase 4)

* The escalation tool (sudo / doas / none), admin group membership and the
  passwordless option are ALWAYS the user's explicit choices. Defaults are:
  no tool, unprivileged, password required.
* Passwordless (NOPASSWD / `permit nopass`) fails validation unless the user
  picked a tool AND marked the account privileged; the GUI shows a DANGEROUS
  warning under the checkbox when enabled.
* sudoers snippets are group-based (`%wheel`/`%sudo`), written to
  **/etc/sudoers.d/lingua mode 0440** and validated with `visudo -c` (chroot
  first, host fallback). A snippet that fails validation is DELETED and the
  install fails — a broken sudoers is never left on disk.
* /etc/doas.conf is written **mode 0400** and validated with `doas -C` in the
  chroot; failure removes the file and fails the install.
* NixOS renders `security.sudo.enable` / `security.doas.enable` +
  `wheelNeedsPassword` into configuration.nix (declarative — no imperative
  config writes).
* Unit tests run the REAL `visudo -c` against generated snippets (valid ones
  pass, garbage fails), proving the validation path is genuinely wired.

## Attack surface notes

* The socket is 0666 on the live ISO: acceptable there (single operator, no
  other users). On a multi-user host, start the daemon with
  `linguad --socket-group <group>`: the socket becomes `root:<group>` mode
  0660, and only the operator group can connect. An unknown group name is a
  hard startup error. (A polkit-style handshake remains a possible future
  tightening.)
* The JSON parser is bounds-checked **and** recursion-capped at 64 nesting
  levels (arrays/objects) since phase 3 — a hostile client gets
  "nesting too deep" instead of exhausting the C stack, whatever the line
  length. Covered by unit tests (63-deep parses, 100-deep rejected).
* All downloads go over HTTPS from the distro's official hosts; the ISO build
  pins Limine/xbps-static/nix URLs (verified 2026-12-09).
