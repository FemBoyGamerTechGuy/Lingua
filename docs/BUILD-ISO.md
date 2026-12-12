# Lingua — building the ISO

One-time setup, then three commands, in this order:

```sh
make                     # 1. the installer binaries
./scripts/build-kernel.sh   # 2. kernel + modules
sudo ./scripts/build-iso.sh # 3. the ISO (root for debootstrap)
./scripts/run-qemu.sh --iso lingua-7.3.8.iso --disk testdisk.qcow2   # 4. boot it
```

## Requirements (build host)

* Linux with root (or a container) for the debootstrap chroot
* `gcc make libcrypt-dev` — to build the installer itself
* Kernel build: `bc bison flex libelf-dev libssl-dev cpio kmod perl python3 rsync xz-utils`
* ISO: `debootstrap xorriso squashfs-tools curl initramfs-tools clang lld
  llvm nasm mtools make` — plus `findmnt mount umount mountpoint`
  (util-linux — the mount-safety guard and cleanup need them).
  `clang/lld/llvm/nasm/mtools` build **Limine from source** (the v12
  release tarballs are source-only; see step 3).
* QEMU for testing: `qemu-system-x86 qemu-utils ovmf` (UEFI test boots)

Debian/Ubuntu one-liner for everything:

```sh
sudo apt install build-essential libcrypt-dev bc bison flex libelf-dev \
     libssl-dev cpio kmod perl python3 rsync xz-utils \
     debootstrap xorriso squashfs-tools curl initramfs-tools \
     clang lld llvm nasm mtools make \
     qemu-system-x86 qemu-utils ovmf
```

Both build scripts run a **preflight** that checks every host tool (and
the kernel script compile-probes the libssl/libelf headers) and prints
the exact install line for your distro (auto-detected from os-release)
plus Debian, Arch, Fedora and Void lines — BEFORE downloading or
building anything. `build-iso.sh` also HEAD-checks every download URL
(xbps, nix, limine, kernel, the Debian mirror) up front so a 404 fails
in seconds, not after a 20-minute step; already-cached tarballs are not
re-checked (offline re-runs keep working).

## 1. Build the installer

```sh
make            # bin/lingua, bin/linguad, bin/lingua-gui, bin/lingua-gui-demo
make check      # 404 unit tests must pass (visudo/doas validation tests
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
for Debian, Arch, Fedora and Void.

Downloads `linux-7.3.8.tar.xz` from cdn.kernel.org and builds a live-ISO
tuned config:

* virtio/KVM/Hyper-V/VMware/Xen built in (installer is VM-only in phase 1)
* ext4/btrfs/xfs/f2fs/vfat/squashfs/overlayfs built in, plus the
  squashfs zlib+xz decompressors (the live root is an xz squashfs)
* ATA/AHCI and QEMU IDE disks, so the medium is always visible
* WiFi chipsets (iwlwifi, ath9k/10k/11k, rtl, mt7921, ralink, broadcom)
  as modules for the live environment
* DRM + Nouveau for the live session; virtio-gpu/QXL for the VM display
* framebuffer console (fbcon) + Bochs/EFI/VESA/simplefb DRM, so boot
  messages, systemd's `[ OK ]` status and the CLI wizard are visible on
  the local display (tty0) — not only on the serial console. QEMU's
  default stdvga needs `DRM_BOCHS`; firmware GOP/VBE needs the
  system-framebuffer drivers
* EFI stub support for EFISTUB installs

After `make olddefconfig` the script runs
**`scripts/kernel-config-check.sh`** against the final `.config` and
FAILS the build listing every required symbol that did not stick —
`setopt` silently ignores unknown symbols and olddefconfig drops
options whose dependencies vanished, so the final config is the only
thing worth trusting (this is how the `OVERLAYFS` typo survived: the
real symbol is `OVERLAY_FS`, and the config had no overlayfs at all).

The script then runs `make modules_install` (with `/sbin:/usr/sbin` on
PATH so depmod is found) and leaves the result in
`build/linux-7.3.8/modules/` containing `modules.dep`, `kernel/…`
DIRECTLY — that is the layout `build-iso.sh` bind-mounts onto the live
chroot's `/lib/modules/7.3.8`. The `build`/`source` symlinks are
removed (they point into the build tree and are useless on the ISO).

Kernel image: `build/linux-7.3.8/arch/x86/boot/bzImage`
(aarch64: `arch/arm64/boot/Image`). Modules: `build/linux-7.3.8/modules/`.

The version is pinned in the script (`--version 7.3.8`). When a new stable
release comes out, pass `--version 7.4` (say) after verifying it on
kernel.org.

## 3. Build the ISO

```sh
sudo ./scripts/build-iso.sh                 # or: doas ./scripts/build-iso.sh
sudo ./scripts/build-iso.sh --gtk           # ALSO bundle the GTK4 wizard
                                            # (binary + libgtk-4-1 runtime +
                                            # dbus + a "GUI, GTK4" boot entry)
sudo ./scripts/build-iso.sh --firmware      # ALSO ship real-hardware firmware
sudo ./scripts/build-iso.sh --clean         # full rebuild: wipes live-root
                                            # + engine cache + stage tree
sudo ./scripts/build-iso.sh --arch aarch64  # arm64 (UEFI-only) image
```

Run it as root (`sudo ./scripts/build-iso.sh` or `doas ./scripts/build-iso.sh`).
Outputs (ISO, `iso-root/`, `build/`) are chowned back to the invoking
user (`$SUDO_USER`/`$DOAS_USER`) at the end and on failure — running
under doas no longer leaves root-owned trees that break later non-root
commands.

**The live boot layout** (this is Debian's `live-boot`, NOT dracut):

* the live userspace is packed to `/live/filesystem.squashfs` — the
  filename `live-boot` scans for (manpage: "Example file structure:
  /live/filesystem.squashfs")
* the kernel cmdline uses **`boot=live`** — `root=live:LABEL=…` is
  dracut syntax that Debian's initramfs-tools does not understand and
  was the cause of the original "ALERT! live:LABEL=LINGUA does not
  exist" boot failure
* the squashfs must still contain the **empty mountpoint directories**
  `/dev`, `/proc`, `/sys`, `/run` even though their contents are
  excluded: initramfs-tools' `init-bottom` moves `/dev`, `/run`, `/sys`
  (and `/init` moves `/proc`) onto `${rootmnt}`, and `run-init` opens
  `${rootmnt}/dev/console`. Without the dirs PID 1 panics with
  "mount point does not exist". `build-iso.sh` recreates them with
  mksquashfs `-p` pseudo-dirs and hard-fails if any is absent from the
  finished image. mksquashfs's `-e` consumes every argument after it as
  an exclude pattern, so `-p`/`-noappend`/`-comp xz` must all precede it
  — with the old order the image was gzip and appended to instead of
  rebuilt
* `live-boot` mounts the squashfs and puts a writable tmpfs overlay on
  it (kernel `OVERLAY_FS` + `BLK_DEV_LOOP` are required — verified by
  kernel-config-check.sh)
* **everything the installer needs is inside the squashfs**: the
  lingua/linguad binaries, the GUIs, xbps-static, the whole nix store,
  profiles, tz data — installed into the live root before `mksquashfs`

**Live session startup** (all inside the squashfs):

* `lingua-live-marker.service` creates `/run/lingua-live` and
  `/run/lingua-live-device` AT BOOT (`/run` is tmpfs — the old
  build-time marker never existed at runtime). The device file is what
  `backend/disks.c` reads to exclude the boot medium from the install
  target list. The unit is conditioned on `/run/live/overlay` (where
  live-boot 1:20250815 puts the writable overlay; older live-boot used
  `/run/overlay`). Both lines must use the `|` **trigger** prefix — it
  ORs trigger conditions but does not OR with the previous line, so
  prefixing only one made systemd AND the two paths and skip the unit
  (marker files then missing, so the installer might list the live
  medium as an install target).
* `linguad.service` starts the privileged backend on `/run/linguad.sock`
* `lingua-session.service` reads `lingua.session=gui|gtk|cli` from
  `/proc/cmdline` and starts either `lingua-desktop` (backend + X11
  wizard on tty1, or the GTK4 wizard when `gtk` is selected and the ISO
  was built with `--gtk`) or the CLI wizard; it prints
  **`LINGUA-LIVE-READY`** right before the session starts —
  `scripts/boot-test.sh` greps for that line. The unit **owns tty1**
  (`Conflicts=getty@tty1.service`): without that, getty restarts and
  its tty reset SIGHUPs `startx` right after boot, so the GUI randomly
  never appeared. `StandardOutput=tty` is required too — with
  `inherit`, the CLI wizard writes its prompts to the journal and the
  QEMU window shows a blank tty1.
* autologin (root) on the serial console via a getty override drop-in
  (tty1 belongs to the session unit; its getty autologin drop-in remains
  but is preempted by `Conflicts=getty@tty1.service`). Every limine entry
  uses `console=ttyS0,115200 console=tty0`: serial comes first so printk
  reaches ttyS0, tty0 is last so `/dev/console` (and systemd's
  `[ OK ]` status) lands in the QEMU window. The READY marker is
  written to `/dev/ttyS0` explicitly, so `boot-test.sh` keeps working
  headless (`-vga none`); a `/run` once-flag prevents the unit and the
  serial login from printing it twice. A serial login always starts the
  CLI, never a second GUI session fighting over display :0/vt1.

**Limine is built from source** (the v12.x release tarball is
SOURCE-ONLY — the prebuilt binary branches stop at v9): `configure
--enable-bios --enable-bios-cd --enable-uefi-x86-64 --enable-uefi-cd`
(`--enable-uefi-aarch64` on arm64) + `make`, then `bin/limine
bios-install` embeds the BIOS stage 1/2. The built binaries are cached
in `build/cache/limine-12.11.3/` so re-runs skip the build.

The build is **incremental**: `build/live-root` (the debootstrap'd
userspace) and `build/cache/` (engine tarballs, the Limine build) are
kept between runs — a re-run skips debootstrap, downloads and the
Limine compile, and just re-stages + re-packs. Use `--clean` when you
want a from-scratch build (e.g. after changing the debootstrap package
list). Every step checks its own result; the script stops at the FIRST
failure with a clear error instead of marching on (`set -euo pipefail`
+ explicit checks).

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
   curl, mkinitramfs, clang/lld/llvm/nasm/mtools for the Limine build,
   the mount helpers) is checked BEFORE anything is deleted or
   downloaded; then every download URL is HEAD-checked (cached items
   skipped). Missing tools or dead URLs abort immediately.
1. Stage tree `iso-root/` (boot/, EFI/BOOT/, lingua-profiles/, live/).
2. Live userspace: `debootstrap --variant=minbase trixie` with one
   `--include=` list (`LIVE_PACKAGES` in the script — debootstrap
   OVERWRITES its include list on repeated flags, so it must stay one
   flag) containing **live-boot + live-boot-initramfs-tools** and the
   tools the installer drives (parted/fdisk, mkfs.*, iw, wpasupplicant,
   dhcpcd, debootstrap, arch-install-scripts, xorriso, squashfs-tools,
   initramfs-tools, X server/fonts/sudo/opendoas). The list is checked
   against `dpkg` on every run and missing packages are installed with
   apt, so a `live-root` kept from an older build heals instead of
   producing another broken ISO. With `--firmware` the
   non-free-firmware component is enabled and firmware-linux-free,
   firmware-misc-nonfree, firmware-realtek and firmware-iwlwifi are
   added (real hardware; NOT needed for QEMU). **Kept between runs.**
3. Bundled engines, each checked against what is already in the live
   root and downloaded only through the persistent `build/cache/`:
   **xbps-static** (Void) from `repo-default.voidlinux.org/static`
   (`xbps-static-latest.<arch>-musl.tar.xz`), **nix 2.36.0** static
   tarball from `releases.nixos.org` (the full `/nix/store`, ~270 MB,
   ends up compressed inside the squashfs) — debootstrap and pacstrap
   come from step 2, dnf runs via Everything-tree `--repofrompath` on
   the installed system.
4. Lingua binaries, the session scripts and systemd units, profiles
   and tz data — all into the LIVE ROOT (inside the squashfs).
5. Kernel `bzImage` → `iso-root/boot/vmlinuz-7.3.8`; the initramfs is
   built INSIDE the live chroot with `mkinitramfs 7.3.8` (found at
   `/usr/sbin` or `/sbin`, called with a sbin-safe PATH) with live-boot
   installed and OUR module tree bind-mounted at `/lib/modules/7.3.8` —
   never the host kernel. The result is hard-checked with `lsinitramfs`
   for `/scripts/live` and the live-boot payload (without them PID 1
   dies sourcing the missing script and the kernel panics). **Limine
   v12.11.3** is built from source, binaries cached, + `limine.conf`
   with `serial: yes` and serial console entries.
6. Live userspace squashed into `iso-root/live/filesystem.squashfs`
   (`-e proc -e sys -e dev -e run -e boot`, `-no-xattrs`, `-comp xz`).
7. `xorriso -as mkisofs` hybrid BIOS+UEFI image (Rock Ridge only —
   no Joliet, it only warned about the long Nix paths), then
   `bin/limine bios-install` on the ISO — a hard requirement for BIOS
   boots.

Output: `lingua-7.3.8-<arch>.iso` (hybrid: BIOS *and* UEFI boot from the same file).

## 4. Test it

```sh
./scripts/make-vdisk.sh --name testdisk --size 40G
./scripts/run-qemu.sh --iso lingua-7.3.8-x86_64.iso --disk testdisk.qcow2            # BIOS
./scripts/run-qemu.sh --iso lingua-7.3.8-x86_64.iso --disk testdisk.qcow2 --uefi    # UEFI

# headless: boots BIOS (and UEFI with --uefi), watches the serial
# console for LINGUA-LIVE-READY, exits 0/1 — for CI and quick checks
./scripts/boot-test.sh lingua-7.3.8-x86_64.iso
./scripts/boot-test.sh lingua-7.3.8-x86_64.iso --uefi
```

See [TESTING.md](TESTING.md) for the full test matrix.

`run-qemu.sh` adds `-usb -device usb-tablet` and
`-display gtk,show-cursor=on`. The absolute tablet means the guest
pointer follows the host pointer without a QEMU mouse grab (which can
hide the cursor in the GTK/SDL window); QEMU 10's default `pc` machine
has USB disabled, so `-usb` is required for the tablet. QEMU's HMP
`screendump` does not include the cursor layer — verify the pointer in
the real window, or capture the host screen with
`ffmpeg -f x11grab -draw_mouse 1`.

## Notes

* Everything downloads from the network at ISO build time **and** at install
  time — the ISO deliberately contains no distro packages, so installs are
  always current.
* Limine release URL and xbps-static/nix tarball URLs are pinned in the
  script; bump them when upstream moves (all verified 2026-12-10).
* The ISO boots to an autologin root shell on the serial console;
  `lingua.session=gui` (the first limine entry) starts the backend + X11
  wizard, the CLI entries run the CLI wizard. The boot medium is never
  offered as an install target (`/run/lingua-live-device`).
