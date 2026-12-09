# Lingua — architecture

```
                 ┌───────────────────────────────────────────────┐
                 │                LIVE ISO (kernel 7.3.8)        │
                 │                                               │
  root shell ────►  bin/lingua (CLI wizard, advanced users)      │
                 │        │                                      │
                 │        ▼ calls directly (root)                │
                 │   backend/install.c  ── orchestrator          │
                 │     ├── disks.c       partition + mkfs + fstab│
                 │     ├── net.c        wifi scan + login       │
                 │     ├── locale.c     tz/country + accounts    │
                 │     ├── bootloader.c  GRUB/Limine/...         │
                 │     ├── catalog.c     distro-aware data      │
                 │     └── engines/                              │
                 │          ├── engine_debootstrap.c (Debian/Ubuntu)
                 │          ├── engine_pacstrap.c    (Arch)      │
                 │          ├── engine_dnf.c         (Fedora)     │
                 │          ├── engine_xbps.c        (Void)       │
                 │          └── engine_nix.c         (NixOS)      │
                 │                                               │
                 │   usr/sbin/linguad ── root daemon             │
                 │        ▲ UNIX socket /run/linguad.sock        │
                 │        │ JSON lines (docs/PROTOCOL.md)        │
                 │        │                                      │
  desktop user ──►  GUI (phase 2) / bin/lingua-gui-demo           │
                 │        unprivileged, no disk access at all    │
                 └───────────────────────────────────────────────┘
```

## The privilege split (the core design rule)

* **The backend owns every privileged operation.** Partitioning, mkfs,
  mounts, chroots, package installs — all of it happens inside `linguad`
  (or in the root-run CLI), always behind the same internal API
  (`install_execute()` and friends).
* **The frontend is dumb.** The CLI and the GUI collect *choices*; they never
  run privileged commands. The GUI cannot even see block devices except
  through the daemon's `disks_list` reply.
* **One wire format.** Choices travel as the same JSON profile both ways:
  wizard → daemon (`install` op), wizard → disk (export), disk → installer
  (`lingua apply`). No formatting drift between frontends.

## Process model

`linguad` serves one client connection at a time (a live installer has one
operator). Each request is a single JSON line; each reply is a single JSON
line. An `install` op forks a child that runs `install_execute()` with a log
sink recording a rolling tail, so `install_status` polls can render progress
in the GUI while the heavy work streams by.

## VM guard (phase 1 safety)

Before any destructive step, `install_execute()` → `preflight()` calls
`vm_guard_allow()`. Detection, in order:

1. `systemd-detect-virt --vm` output ≠ `none`
2. DMI strings (`product_name`, `sys_vendor`, `board_name`) matching
   QEMU/KVM/VMware/VirtualBox/Xen/Hyper-V/Parallels/bhyve
3. the `hypervisor` flag in `/proc/cpuinfo`

If all three come up empty → bare metal → **refuse** (exit code 3), with the
reason printed. `LINGUA_UNSAFE=1` is the documented developer override that
converts a refusal into a loud warning. This is what makes it safe to develop
the installer on your workstation: it will not wipe your real disk no matter
what a profile says.

Also in preflight, before any write: internet connectivity (installs are
network-only), target disk existence, minimum-size check per distro,
"is-installer-medium" refusal (can't wipe the USB you booted from), and
full profile validation.

## Engines

An engine is one `install(profile, disk)` function per distro family. All
engines share the helpers in `engine_util.c` — timezone, locale, hostname,
fstab, repo configuration, NVIDIA install, desktop install — so distro
specifics stay small:

* **debootstrap** (Debian/Ubuntu): `debootstrap --variant=minbase
  --include=… <suite> <target> <mirror>`, then chroot `apt` for kernel,
  driver, desktop.
* **pacstrap** (Arch): geo mirrorlist, `pacstrap -K`, pacman.conf tweaks for
  `[multilib]` / `[extra-testing]`, keyring init.
* **dnf** (Fedora): `dnf --installroot --releasever --repofrompath` against
  the Everything tree; RPM Fusion release RPMs when the toggle is on.
* **xbps** (Void): static `xbps-install -r` from the bundled
  `xbps-static` tarball (no host chroot needed); runit services via
  `runsvdir` symlinks; `xbps-reconfigure -f linux` for dracut.
* **nix** (NixOS): renders the whole profile into `configuration.nix`
  (verified 26.11 option names: `boot.loader.limine.enable`,
  `services.desktopManager.gnome.enable`, `hardware.nvidia.open`,
  `users.users.<n>.initialHashedPassword`, …) and runs `nixos-install`.

The catalog (`backend/catalog.c`) is pure data: repos, NVIDIA package sets,
DE metapackages, mirrors, minimum disk sizes. The GUI renders it directly
over IPC; tests assert against it (so a package rename fails `make check`).

## Bootloader policy

BIOS (MBR) deliberately offers only GRUB and Limine — the two BIOS boot
loaders with reliable, well-documented MBR installs. Limine's config is
generated in v12 syntax (`protocol: linux`, `path:`, `module_path:`,
`cmdline:`), and `limine bios-install` writes the MBR stage. UEFI adds
systemd-boot (`bootctl install`) and EFISTUB (kernel-on-ESP).

## Failure handling

Every step that can fail takes a `char **err` and returns false with a
malloc'd human-readable message; the orchestrator stops at the first failure
and reports it. The same messages go to the CLI stderr, the daemon log tail,
and `/var/log/lingua/linguad.log` on the ISO. Nothing destructive happens
before every check in preflight has passed.
