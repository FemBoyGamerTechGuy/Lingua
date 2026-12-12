# Lingua — testing (QEMU only)

Lingua phase 1 is **VM-only by design**: the installer refuses bare metal
(see SECURITY.md). All testing happens in QEMU/KVM against qcow2 disks.

## The real build order (first run)

```sh
make                        # 1. installer binaries (bin/lingua, linguad, GUIs)
make check                  # 404 unit tests (skip semantics: a missing
                            # visudo/doas SKIPs visibly, counted in the summary)
./scripts/build-kernel.sh   # 2. kernel + modules/ (runs its own preflight
                            #    and kernel-config-check.sh)
sudo ./scripts/build-iso.sh  # 3. the ISO (root; incremental; --clean for
                            #    from-scratch; --gtk; --firmware; --arch aarch64)
./scripts/make-vdisk.sh --name testdisk --size 40G   # disposable target
./scripts/run-qemu.sh --iso lingua-7.3.8-x86_64.iso --disk testdisk.qcow2
```

Host packages for all of the above (Debian):
`build-essential libcrypt-dev flex bison bc libelf-dev libssl-dev cpio kmod
perl python3 rsync xz-utils debootstrap xorriso squashfs-tools curl
initramfs-tools clang lld llvm nasm mtools make qemu-system-x86 qemu-utils ovmf`.

## Boot smoke test (headless, exit-code driven)

```sh
./scripts/boot-test.sh lingua-7.3.8-x86_64.iso            # BIOS
./scripts/boot-test.sh lingua-7.3.8-x86_64.iso --uefi     # + UEFI via OVMF
./scripts/boot-test.sh lingua-7.3.8-x86_64.iso --timeout 600 --mem 8192
```

Boots the ISO with `-display none`, captures the serial console to a file
(limine.conf gives every entry `console=ttyS0,115200 console=tty0`; the
session writes the READY marker to `/dev/ttyS0` explicitly) and waits up to
`--timeout` seconds (default 300) for **`LINGUA-LIVE-READY`** — printed by
the live session unit right before the wizard starts. Exit 0 = every
requested boot path (BIOS, and UEFI with `--uefi`) reached the live
session; non-zero otherwise, with the last 30 serial lines printed and a
full log saved next to the ISO (`<iso>-boot-test.log`).

This is the FIRST thing to run after `build-iso.sh`: it catches
kernel/initramfs/live-boot failures ("ALERT! /live does not exist" style),
a missing squashfs, and a dead session startup in one shot.

## Local display boot check (QEMU window)

`boot-test.sh` is serial-only and will not catch a dead framebuffer or a
missing pointer. Boot the same ISO in a real window and check all three
session types:

```sh
./scripts/run-qemu.sh --iso lingua-7.3.8-x86_64.iso
```

Expected in the QEMU window:

1. systemd's `[ OK ]` lines and the `LINGUA-LIVE-READY (session=gui)`
   marker are visible during boot (not just on the serial console).
2. The X11 wizard renders at 1024x768; the mouse pointer is visible and
   moves without clicking or grabbing the window.
3. Menu entry 2 (GTK4) renders the GTK wizard; entry 3 (CLI) shows the
   text wizard on tty1 with the distro list.

`/proc/fb` should list `bochs-drmdrmfb`, `/dev/fb0` and
`/dev/dri/card0` must exist, and `Xorg` should use the `modesetting`
driver (check `/var/log/Xorg.0.log`). QEMU's HMP `screendump` omits the
cursor layer, so a screendump that shows the wizard but no cursor is not
a failure; capture the host screen with `ffmpeg -f x11grab -draw_mouse 1`
or look at the window directly.

Use `--snapshot` for a throwaway run (disk untouched), omit it to really
install. `--uefi` for the UEFI path, default is BIOS/SeaBIOS.
`--serial` for headless/serial-console runs.

## Host-side tests (no VM needed)

```sh
make check     # 404 unit tests: JSON, profile round-trip + validation rules,
              # catalog data (package names), partition planning, bootloader
              # policy, Limine config syntax, NixOS option names, wifi parse,
              # world map hit-testing (Paris/Kansas/ocean/wrong-country),
              # XBPS_ARCH assignment for the static xbps, visudo/doas
              # validation (real validators when installed, else visible SKIP)
./bin/lingua dryrun profiles/arch-plasma.json   # plan only, prints sfdisk script

# harnesses with no build needed:
unshare --user --map-root-user --mount --pid --fork \
    bash tests/mount-safety/run.sh        # 15 checks of the real cleanup code
bash tests/preflight-kernel/run.sh        # 38 checks of the kernel preflight
bash tests/iso-packages/run.sh            # 58 checks of the live-root package
                                          # list (single --include=, real
                                          # package names, initramfs guard,
                                          # live-boot overlay paths, squashfs
                                          # virtual-fs mountpoints)
```

## GUI smoke test (no VM, no root)

The wizard is driven end-to-end by an external synthetic-input driver:

```sh
Xvfb :99 -screen 0 1024x768x24 &
./bin/linguad --test &
DISPLAY=:99 python3 scripts/gui-smoke.py
# -> shots/page-*.png, 16 unique captures, PASS/FAIL per page
```

It clicks through all 12 pages (XSendEvent buttons), types into the
account fields (synthetic keys), clicks France on the map, picks a disk,
runs the simulated install and verifies every captured page is non-blank
with PIL. Exit code is non-zero on any failure — usable directly in CI.

## Mirror speed test

`mirrors_test` probes each candidate mirror with a 5s-budget curl request
(only latency matters, any HTTP answer counts; 0ms results are treated as
unreachable). Verified live from this environment: Debian 4-mirror ranking
returned 242–654ms real latencies. In `linguad --test` the op returns a
stable simulated ranking so the GUI page is CI-drivable. The last ranking is
cached at /run/lingua-mirror-cache.json on the live ISO.

## The QEMU matrix (run before any release)

| # | Scenario | Expect |
|---|---|---|
| 1 | BIOS + Debian + GNOME + GRUB | installs, boots to gdm |
| 2 | BIOS + Arch + Plasma + Limine | installs, boots to sddm |
| 3 | UEFI + Debian + GRUB | ESP created, boots via `Lingua` boot entry |
| 4 | UEFI + Arch + systemd-boot | `bootctl install` OK, boots |
| 5 | UEFI + Fedora 45 + GNOME + RPM Fusion | RPM Fusion release RPMs install |
| 6 | BIOS + Void + GNOME | runit services linked, boots |
| 7 | UEFI + NixOS 26.11 + limine | configuration.nix renders, nixos-install runs |
| 8 | Wi-Fi: `wifi_scan` with `-netdev user` (no wifi) | graceful "no wireless interface" |
| 9 | Manual partitioning profile | exact layout applied |
| 10 | Small disk (4G) with GNOME | preflight refusal with min-size message |
| 11 | Target = installer's own medium | refusal |
| 12 | `LINGUA_UNSAFE=1` on bare metal | loud warning + install proceeds |
| 13 | No network (QEMU `-net none`) | refusal before any disk write |
| 14 | `lingua apply` replay of an exported profile | identical result |
| 15 | Interrupt (cancel) mid-install | clean abort, no half-written fstab claims success |

### Wi-Fi testing trick

QEMU user networking has no Wi-Fi. To exercise the Wi-Fi path, attach a
USB Wi-Fi adapter to a physical machine's VM (`-device usb-host,...`) or run
the live ISO on a laptop inside KVM with a passthrough card. The scan/login
code paths are covered by unit tests for parsing; the radio path is
hardware-in-the-loop testing.

### Verifying the install

Inside the VM after a successful install:

```sh
ls /sys/firmware/efi          # UEFI boot? (present = yes)
cat /etc/fstab                # UUID-based, ESP mounted umask=0077
systemctl get-default         # graphical.target with a DE
journalctl -b -p err          # boot errors
nvidia-smi                    # when a driver was installed (vGPU passthrough)
```

From the host, inspect the qcow2 without booting:

```sh
qemu-nbd --connect=/dev/nbd0 testdisk.qcow2   # then examine partitions
qemu-nbd --disconnect /dev/nbd0
```

## aarch64 testing (phase 3)

Build: `sudo ./scripts/build-iso.sh --arch aarch64` (arm64 userspace, aarch64
engine tarballs, Limine BOOTAA64.EFI, UEFI-only ISO — no BIOS stage).
Boot recipe (verified in this environment with a real Alpine aarch64 ISO
under TCG, ~32s to login):

```sh
./scripts/run-qemu.sh --iso lingua-7.3.8-aarch64.iso --arch aarch64 --uefi
# equivalent direct invocation:
qemu-system-aarch64 -machine virt -cpu cortex-a72 -m 1024 \
    -drive if=pflash,format=raw,readonly=on,file=/usr/share/AAVMF/AAVMF_CODE.fd \
    -cdrom lingua-7.3.8-aarch64.iso -boot d -serial mon:stdio
```

Firmware: `apt install qemu-efi-aarch64` (AAVMF_CODE.fd / QEMU_EFI.fd).
Void/Debian aarch64 repo URLs used by the engines were verified reachable
(HTTP 200); engine arch handling (debootstrap --arch=arm64, Void aarch64
repo) is unit-tested via profile defaults.

## What "phase 1 stable" means

All 15 matrix rows green on both BIOS and UEFI, `make check` green, exported
profiles replayable, and no scenario where the installer claims success
while leaving an unbootable disk. Until then: VMs only, `LINGUA_UNSAFE=1`
required for bare metal.
