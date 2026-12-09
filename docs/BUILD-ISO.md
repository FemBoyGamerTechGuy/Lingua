# Lingua — building the ISO

One-time setup, then two commands.

## Requirements (build host)

* Linux with root (or a container) for the debootstrap chroot
* `gcc make libcrypt-dev` — to build the installer itself
* Kernel build: `bc bison flex libelf-dev libssl-dev dwarves cpio zstd`
* ISO: `xorriso squashfs-tools debootstrap curl`
* QEMU for testing: `qemu-system-x86 qemu-utils ovmf` (UEFI test boots)

Debian/Ubuntu quick install:

```sh
sudo apt install build-essential libcrypt-dev bc bison flex libelf-dev \
     libssl-dev dwarves cpio zstd xorriso squashfs-tools debootstrap curl \
     qemu-system-x86 qemu-utils ovmf
```

## 1. Build the installer

```sh
make            # bin/lingua, bin/linguad, bin/lingua-gui-demo
make check      # 94 unit tests must pass
```

## 2. Build the kernel (7.3.8)

```sh
./scripts/build-kernel.sh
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
sudo ./scripts/build-iso.sh
```

Stages:

1. Stage tree `iso-root/` (boot/, EFI/BOOT/, usr/bin, data dirs).
2. Live userspace: `debootstrap --variant=minbase trixie` + the tools the
   installer drives (parted, sfdisk, mkfs.*, iw, wpa_supplicant, dhcpcd,
   debootstrap, arch-install-scripts, xorriso, squashfs-tools).
3. Bundled engines: **xbps-static** (Void) from
   `repo-default.voidlinux.org/static`, **nix 2.36.0** static tarball from
   `releases.nixos.org` — debootstrap and pacstrap already come from step 2,
   dnf is used via Everything-tree `--repofrompath` on the installed system.
4. Lingua binaries + profiles + tz data (`iso3166.tab`, `zone1970.tab` for
   the country map).
5. Kernel `bzImage` → `iso-root/boot/vmlinuz-7.3.8` + **Limine v12.11.3**
   binaries (limine-bios.sys, BIOS/UEFI CD boot images, BOOTX64.EFI) +
   generated `limine.conf` with the live entries.
6. Live userspace squashed into `iso-root/live/squashfs.img`.
7. `xorriso -as mkisofs` hybrid BIOS+UEFI image
   (per Limine USAGE.md), then `limine bios-install` on the ISO for the
   MBR/el-torito stage.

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
