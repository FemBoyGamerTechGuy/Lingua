# Lingua — building the ISO

One-time setup, then two commands.

## Requirements (build host)

* Linux with root (or a container) for the debootstrap chroot
* `gcc make libcrypt-dev` — to build the installer itself
* Kernel build: `bc bison flex libelf-dev libssl-dev dwarves cpio zstd`
* ISO: `xorriso squashfs-tools debootstrap curl initramfs-tools` plus
  `findmnt mount umount mountpoint` (util-linux — the mount-safety
  guard and cleanup need them; preflight checks and reports all)
  — `build-iso.sh` runs a preflight that checks debootstrap, xorriso,
  mksquashfs, curl and mkinitramfs and prints exactly what is missing
  plus the apt-get line, BEFORE deleting or downloading anything
* `limine` (or the limine-host tool built from the tarball) for the
  BIOS stage-1 install — the script dies with a clear error without it
* QEMU for testing: `qemu-system-x86 qemu-utils ovmf` (UEFI test boots)

Debian/Ubuntu quick install:

```sh
sudo apt install build-essential libcrypt-dev bc bison flex libelf-dev \
     libssl-dev dwarves cpio zstd xorriso squashfs-tools debootstrap curl \
     initramfs-tools limine qemu-system-x86 qemu-utils ovmf
```

## 1. Build the installer

```sh
make            # bin/lingua, bin/linguad, bin/lingua-gui, bin/lingua-gui-demo
make check      # 399 unit tests must pass (visudo/doas validation tests
                # SKIP visibly with a reason + skip count in the summary
                # when sudo/opendoas is not installed on the host)
make gui-gtk    # optional: bin/lingua-gui-gtk (needs libgtk-4-dev;
                # auto-skips with a note when gtk4 is absent)
```

## 2. Build the kernel (7.3.8)

```sh
./scripts/build-kernel.sh
```

A **preflight** runs first and checks every host dependency BEFORE
downloading or building anything: flex, bison, bc, gcc/make, perl,
python3, cpio, kmod, rsync, xz/tar/curl, plus real compile probes for
the libssl and libelf development headers (missing headers otherwise
only explode deep inside `make`). If anything is missing it prints the
exact install line for your distro (auto-detected from os-release) and
for Debian, Arch, Fedora and Void:

```
apt install flex bison bc gcc make perl python3 cpio kmod rsync libssl-dev libelf-dev xz-utils curl
pacman -S flex bison bc gcc make perl python cpio kmod rsync libelf openssl xz curl
dnf install flex bison bc gcc make perl python3 cpio kmod rsync openssl-devel elfutils-libelf-devel xz curl
xbps-install flex bison bc gcc make perl python3 cpio kmod rsync libelf-devel openssl-devel xz curl
```

Downloads `linux-7.3.8.tar.xz` from cdn.kernel.org and builds a live-ISO
tuned config:

* virtio/KVM/Hyper-V/VMware/Xen built in (installer is VM-only in phase 1)
* ext4/btrfs/xfs/f2fs/vfat/squashfs/overlayfs built in — no initramfs gymnastics
* WiFi chipsets (iwlwifi, ath9k/10k/11k, rtl, mt7921, ralink, broadcom)
  as modules for the live environment
* DRM + Nouveau for the live session; virtio-gpu/QXL for the VM display
* EFI stub support for EFISTUB installs

Kernel lands in `build/linux-7.3.8/arch/x86/boot/bzImage`.

The version is pinned in the script (`--version 7.3.8`). When a new stable
release comes out, pass `--version 7.4` (say) after verifying it on
kernel.org.

## 3. Build the ISO

```sh
sudo ./scripts/build-iso.sh                 # or: doas ./scripts/build-iso.sh
sudo ./scripts/build-iso.sh --gtk           # ALSO bundle the GTK4 wizard
sudo ./scripts/build-iso.sh --clean         # full rebuild: wipes live-root
                                            # + engine cache + stage tree
sudo ./scripts/build-iso.sh --arch aarch64  # arm64 (UEFI-only) image
```

Run it as root (`sudo ./scripts/build-iso.sh` or `doas ./scripts/build-iso.sh`).

The build is **incremental**: `build/live-root` (the debootstrap'd
userspace) and `build/cache/` (engine tarballs: xbps, nix, limine) are
kept between runs — a re-run skips debootstrap and downloads, and just
re-stages + re-packs. Use `--clean` when you want a from-scratch build
(e.g. after changing the debootstrap package list). Every step checks
its own result; the script stops at the FIRST failure with a clear
error instead of marching on (`set -euo pipefail` + explicit checks —
the old blanket `|| true` is gone).

**Mount safety** (the chroot's `/proc` and the bind-mounted module tree
are real mounts): every mount is registered as it happens and the
EXIT/INT/TERM traps unmount in REVERSE order, then sweep for anything a
crashed debootstrap left behind, failing loudly (`!!! umount ... FAILED`
+ a list of what to unmount manually) instead of ignoring errors.
Before any `rm -rf` of `live-root`/`iso-root` the script aborts with
`refusing to delete ...` if `findmnt` shows anything still mounted
under the tree, and all wipes use `rm -rf --one-file-system`. Note the
latter is a backstop, not the primary guard: bind mounts share their
source's device number, so `--one-file-system` cannot recognize them
(verified) — the findmnt check is what actually protects you.

Stages:

0. **Preflight**: every host tool (debootstrap, xorriso, mksquashfs,
   curl, mkinitramfs) is checked and reported BEFORE anything is
   deleted or downloaded; missing tools abort with the apt-get line.
1. Stage tree `iso-root/` (boot/, EFI/BOOT/, usr/bin, data dirs,
   run/ created before the live marker is touched).
2. Live userspace: `debootstrap --variant=minbase trixie` + the tools
   the installer drives (parted, sfdisk, mkfs.*, iw, wpa_supplicant,
   dhcpcd, debootstrap, arch-install-scripts, xorriso, squashfs-tools,
   initramfs-tools for the initramfs build). **Kept between runs.**
3. Bundled engines, each checked against what is already staged and
   downloaded only through the persistent `build/cache/`:
   **xbps-static** (Void) from `repo-default.voidlinux.org/static`,
   **nix 2.36.0** static tarball from `releases.nixos.org` — debootstrap
   and pacstrap come from step 2, dnf runs via Everything-tree
   `--repofrompath` on the installed system. A failed nix/xbps copy
   aborts the build.
4. Lingua binaries + profiles + tz data (`iso3166.tab`, `zone1970.tab`).
5. Kernel `bzImage` → `iso-root/boot/vmlinuz-7.3.8`; the initramfs is
   built INSIDE the live chroot with `mkinitramfs 7.3.8` and OUR module
   tree bind-mounted at `/lib/modules/7.3.8` — never the host kernel.
   **Limine v12.11.3** binaries + generated `limine.conf` with the live
   entries.
6. Live userspace squashed into `iso-root/live/squashfs.img`
   (`-e proc -e sys -e dev -e run`).
7. `xorriso -as mkisofs` hybrid BIOS+UEFI image (per Limine USAGE.md),
   then `limine bios-install` on the ISO — a hard requirement for BIOS
   boots, and a hard error when the tool is missing.

Output: `lingua-7.3.8.iso` (hybrid: BIOS *and* UEFI boot from the same file).

## 4. Test it

```sh
./scripts/make-vdisk.sh --name testdisk --size 40G
./scripts/run-qemu.sh --iso lingua-7.3.8.iso --disk testdisk.qcow2            # BIOS
./scripts/run-qemu.sh --iso lingua-7.3.8.iso --disk testdisk.qcow2 --uefi    # UEFI
```

See [TESTING.md](TESTING.md) for the full test matrix.

## Notes

* Everything downloads from the network at ISO build time **and** at install
  time — the ISO deliberately contains no distro packages, so installs are
  always current.
* Limine release URL and xbps-static/nix tarball URLs are pinned in the
  script; bump them when upstream moves (all verified 2026-12-09).
* The ISO boots straight to a root shell with the CLI wizard available as
  `lingua`. The phase-2 GUI ISO flavor will auto-start `linguad` and the
  desktop-based GUI instead.
