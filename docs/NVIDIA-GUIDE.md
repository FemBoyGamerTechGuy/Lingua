# Lingua — NVIDIA driver guide

Which NVIDIA driver should you pick in Lingua — and why there are several.

All package names below were verified against the live package databases on
2026-12-09. When a distro changes names, update `backend/catalog.c`.

## The short version

| Your GPU | Pick |
|---|---|
| RTX 20 / 30 / 40 / 50 (Turing or newer) | **NVIDIA open kernel module** (`open`) |
| GTX 600 / 700 (Kepler) | **NVIDIA 470 legacy** (`legacy-470`) |
| GTX 400 / 500 (Fermi) | **NVIDIA 390 legacy** (`legacy-390`) |
| No NVIDIA GPU / want pure free software | `none` (Nouveau is already in the kernel) |

Lingua marks the recommended choice for the distro you selected, and the
info panel next to each choice shows exactly which cards it serves.

## Why "open" is now the default on modern cards

Since the 560 driver line, NVIDIA ships **open kernel modules**
(`nvidia-open`) alongside the classic closed module. Same user-space, same
performance. Facts that matter for an installer:

* The open module is what **Arch Linux** now ships as its only kernel
  package (`nvidia-open` 620.85.02 in `[extra]`, plus `nvidia-open-dkms`
  for custom kernels). The old `nvidia` / `nvidia-dkms` packages are gone.
* Turing (RTX 20) and newer GPUs run on GSP firmware — the open module is
  the recommended path for them.
* The open module **requires KMS/modeset**. Lingua enforces this: if you
  pick `open` and turn modeset off, the profile fails validation with an
  explanation instead of installing something that will not boot nicely.
* Kepler and older cards are **not** supported by the open module — that is
  what the 470/390 legacy branches are for.

When you select a driver, Lingua also writes
`/etc/modprobe.d/lingua-nvidia.conf`:

```
options nvidia-drm modeset=1
options nvidia NVreg_OpenRmEnableUnsupportedGpus=1
blacklist nouveau
```

…so you do not have to remember the modeset dance yourself. (With Nouveau
selected, nothing is blacklisted.)

## Package names per distro (the catalog data)

| Distro | open | proprietary | legacy 470 | legacy 390 |
|---|---|---|---|---|
| Debian (non-free) | `nvidia-driver` open flavour | `nvidia-driver` | tesla branch packages | tesla-535 / older |
| Ubuntu (restricted) | `nvidia-driver-580-open` | `nvidia-driver-580` (also -570 lines) | — | — |
| Arch (`extra`) | `nvidia-open`, `nvidia-open-dkms`, `nvidia-utils`, `nvidia-settings` | — (retired upstream) | — | — |
| Fedora (RPM Fusion) | `akmod-nvidia-open` | `akmod-nvidia` + `xorg-x11-drv-nvidia` | — | `akmod-nvidia-390xx` |
| Void (nonfree) | — | `nvidia`, `nvidia-dkms` | `nvidia470-dkms` (620.85/470.256 verified) | `nvidia390-dkms` (390.157) |
| NixOS | `hardware.nvidia.open = true` | `services.xserver.videoDrivers = ["nvidia"]` | — | — |

Version evidence (2026-12-09): Arch `[extra]` nvidia-open 620.85.02; Void
nonfree `nvidia` 620.85.02, `nvidia470-dkms` 470.256.02 ("Kepler"),
`nvidia390-dkms` 390.157 ("GeForce 400, 500 series"); Debian trixie non-free
carries `nvidia-driver` + `nvidia-kernel-dkms` + `nvidia-tesla-*` branches;
Ubuntu resolute restricted carries 535/570/580 lines, each with `-open`.

## The repo toggle you must switch on

The NVIDIA driver is never in a distro's free repos. Lingua shows the
**(needed for NVIDIA drivers)** marker on the exact repo toggle that has to
be on for the distro you picked:

* Debian: `non-free + non-free-firmware + contrib`
* Ubuntu: `restricted`
* Fedora: RPM Fusion (`nonfree` part)
* Void: `void-repo-nonfree`
* NixOS: `nixpkgs.config.allowUnfree = true`
* Arch: the driver lives in `[extra]` (already enabled) — nothing to switch,
  which is why Arch's list has no repo marker.

If you pick a proprietary or open driver without the repo enabled, profile
validation tells you exactly that, with the marker text, before anything
touches the disk.

## Multi-GPU laptops (Optimus)

Phase 1 installs the driver and modeset config; prime offloading profiles
(`prime-sync`, `offload`) are phase 2 — NixOS already gets
`hardware.nvidia.powerManagement.enable` and PRIME options are easy to add
to the generated `configuration.nix` by hand.

## Troubleshooting

* **Black screen after install with a Turing+ card** — you picked the closed
  module on a very new card. Reinstall with `open`, or add
  `NVreg_OpenRmEnableUnsupportedGpus=1` (Lingua adds it automatically).
* **`nvidia-open` fails to build on a custom kernel** — use the `dkms`
  variant (`nvidia-open-dkms` on Arch, `nvidia-dkms` on Void).
* **Very old card not in any list** — it is below Fermi (pre-2010); use
  Nouveau (`none`).
