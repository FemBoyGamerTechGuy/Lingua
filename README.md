# Lingua

**One ISO. Every distro.**

Lingua is a universal Linux installer that ships as its own live ISO, boots a
recent kernel (7.3.8 at the time of writing), and can install *any* of the
major distributions from the network:

| Distro | Engine | Releases |
|---|---|---|
| Debian 13 (trixie) | `debootstrap` | trixie, bookworm |
| Ubuntu 26.04 LTS (resolute) | `debootstrap` | resolute, questing, noble |
| Arch Linux | `pacstrap` | rolling |
| Fedora 45 | `dnf` (Everything tree) | 45, 44 |
| Void Linux | `xbps` (static) | rolling |
| NixOS 26.11 | `nix` (`nixos-install`) | 26.11, 26.05 |

Everything installs **from the network — never from local packages** — so you
always get the latest stable system from your distro's mirrors.

> **PHASE 1 — VM ONLY.** Lingua is under active development. The installer
> **refuses to touch disks on bare metal** until it is stable. Run it in
> QEMU/KVM (scripts provided). Developers can override with
> `LINGUA_UNSAFE=1` (see [docs/SECURITY.md](docs/SECURITY.md)).

## What it does (phase 1 backend)

* **Distro-aware everything.** Pick your distro first; repository choices,
  NVIDIA driver list and desktop packages change to match it. You never see
  another distro's options.
* **Wi-Fi first-class.** Autoscan on boot, pick your network, log in — or use
  ethernet. No network, no install (by design).
* **Partitioning three ways.** Guided (erase + auto-layout), semi-guided
  (edit the sizes), and manual (explicit partition table). UEFI installs get
  a 512 MiB ESP automatically.
* **Bootloaders, curated.** BIOS (MBR) offers only **GRUB** and **Limine**
  (BIOS bootloader support is limited, so we ship the two that are solid).
  UEFI additionally offers **systemd-boot** and **EFISTUB**.
* **NVIDIA, explained.** The driver screen lists what each branch supports
  ("open kernel module — RTX 20 and newer", "470 legacy — GeForce 600/700",
  "390 legacy — GeForce 400/500") with the recommended choice marked and an
  info panel explaining modeset. The installer writes the
  `nvidia-drm modeset=1` modprobe config for you.
  See [docs/NVIDIA-GUIDE.md](docs/NVIDIA-GUIDE.md).
* **Repos with (i) info buttons.** `non-free + non-free-firmware + contrib`
  on Debian, `restricted` on Ubuntu, RPM Fusion on Fedora, `void-repo-nonfree`
  on Void, `multilib`/`extra-testing` on Arch, `allowUnfree` on NixOS —
  each marked **(needed for NVIDIA drivers)** when that is true.
* **Accounts, locale, timezone.** User + optional root password (stored as
  SHA-512 crypt hashes — never plaintext), hostname, locale, and timezone via
  a country map (GUI; the data comes from the same tz database the OS uses).
* **`.json` install profiles.** Save your whole install as JSON, share it,
  edit it, replay it: `lingua apply profile.json`. Same file drives the GUI
  and unattended installs. See [docs/JSON-SPEC.md](docs/JSON-SPEC.md).
* **The GUI is here (phase 2).** `bin/lingua-gui`: an unprivileged X11/Xft
  wizard with the Calamares-style country map (click your country →
  timezone), distro-aware pages, NVIDIA info, live validation and a
  progress view. Zero GUI dependencies beyond libX11+libXft. Drives the
  same root backend over the socket. Try it anywhere with
  `linguad --test & LINGUA_GUI_TEST=1 lingua-gui`. See
  [docs/PHASE2-GUI.md](docs/PHASE2-GUI.md).
* **Privilege split.** The backend (`linguad`) runs as root; the GUI runs
  unprivileged and talks to it over a UNIX socket with a JSON protocol.
  The CLI can run either way. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Build

```sh
make            # bin/lingua, bin/linguad, bin/lingua-gui-demo, bin/lingua-gui
make check      # unit tests (286 tests)
```

Requirements: gcc or clang, make, libc with `crypt(3)` (`libcrypt-dev`).
The GUI additionally needs libX11 + libXft + fontconfig headers
(`libx11-dev libxft-dev libfontconfig-dev`) at build time only — the
resulting binary runs anywhere X runs.

GUI smoke test (headless, no root):

```sh
Xvfb :99 -screen 0 1024x768x24 &
./bin/linguad --test &
DISPLAY=:99 python3 scripts/gui-smoke.py
```

## Build the ISO

```sh
./scripts/build-kernel.sh                 # downloads + builds linux 7.3.8
sudo ./scripts/build-iso.sh               # hybrid BIOS+UEFI ISO (Limine boot)
```

Full walkthrough: [docs/BUILD-ISO.md](docs/BUILD-ISO.md).

## Test in QEMU (the only supported way, for now)

```sh
./scripts/make-vdisk.sh --name testdisk --size 40G
./scripts/run-qemu.sh --iso lingua-7.3.8.iso --disk testdisk.qcow2          # BIOS
./scripts/run-qemu.sh --iso lingua-7.3.8.iso --disk testdisk.qcow2 --uefi   # UEFI
```

Inside the live environment the GUI installer starts automatically
(`lingua-desktop` → root `linguad` + unprivileged `lingua-gui` under X);
`lingua` remains the CLI wizard for advanced users. On any dev box:
`linguad --test & LINGUA_GUI_TEST=1 lingua-gui` runs the whole GUI
against simulated hardware.

## Repository layout

```
common/     JSON parser/writer, profile model, utils, logging, IPC
backend/    linguad (root daemon), engines/ (one per distro family),
            disks, net, locale, bootloader, install orchestrator
cli/        lingua — interactive wizard + apply/export/dryrun
gui/        lingua-gui (X11 wizard), xui toolkit, world map, demo client
scripts/iso/ live session startup (root linguad + unprivileged GUI)
scripts/    build-kernel.sh, build-iso.sh, make-vdisk.sh, run-qemu.sh
profiles/   ready-to-edit .json install profiles
docs/       architecture, NVIDIA guide, JSON spec, security, roadmap
tests/      unit tests (make check)
```

## Documentation

* [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — components, engines, IPC
* [docs/NVIDIA-GUIDE.md](docs/NVIDIA-GUIDE.md) — which driver to pick and why
* [docs/JSON-SPEC.md](docs/JSON-SPEC.md) — the install profile format
* [docs/BUILD-ISO.md](docs/BUILD-ISO.md) — kernel + ISO build
* [docs/TESTING.md](docs/TESTING.md) — QEMU test plan
* [docs/PROTOCOL.md](docs/PROTOCOL.md) — linguad IPC reference
* [docs/SECURITY.md](docs/SECURITY.md) — VM guard, privilege split, hashing
* [docs/PHASE2-GUI.md](docs/PHASE2-GUI.md) — what the GTK GUI will look like
* [docs/ROADMAP.md](docs/ROADMAP.md) — where this is going

## License

GPL-3.0-or-later — see [LICENSE](LICENSE).
