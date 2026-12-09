#!/usr/bin/env bash
# build-iso.sh — build the Lingua live ISO (hybrid BIOS+UEFI, Limine boot).
#
# What goes in:
#   - the freshly built 7.3.8 kernel + installer binaries (lingua, linguad)
#   - a Debian trixie-based live userspace (debootstrap minbase)
#   - ALL install engines bundled: debootstrap, pacstrap, dnf5, xbps-static,
#     nix (static tarball), plus archlinux-keyring for pacstrap
#   - timezone data (iso3166.tab + zone1970.tab) for the country map
#   - Limine bootloader binaries (v12.x)
#
# Requires root for the debootstrap chroot (run with sudo, or in a container
# with the right caps). Network required — everything installs from mirrors.
#
# Usage: sudo ./scripts/build-iso.sh [--kernel-dir DIR] [--out lingua.iso]
set -euo pipefail

VERSION="7.3.8"
OUT_ISO="$(pwd)/lingua-${VERSION}.iso"
KERNEL_DIR="$(pwd)/build/linux-${VERSION}"
ROOT="$(pwd)"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --kernel-dir) KERNEL_DIR="$2"; shift 2 ;;
        --out)        OUT_ISO="$2"; shift 2 ;;
        -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
        *) echo "unknown arg: $1" >&2; exit 1 ;;
    esac
done

if [[ $EUID -ne 0 ]]; then
    echo "build-iso.sh needs root for debootstrap (try: sudo $0)" >&2
    exit 1
fi

[[ -f "$KERNEL_IMG" ]] || { echo "kernel not built at ${KERNEL_IMG}; run scripts/build-kernel.sh first" >&2; exit 1; }
[[ -f "bin/lingua" && -f "bin/linguad" ]] || { echo "installer binaries missing; run make first" >&2; exit 1; }

STAGE="$(pwd)/iso-root"
WORK="$(pwd)/build/live-root"
LIMINE_VER="12.11.3"
LIMINE_URL="https://github.com/limine-bootloader/limine/releases/download/v${LIMINE_VER}/limine-${LIMINE_VER}.tar.gz"

echo "=== 1/7 preparing staging tree ==="
rm -rf "$STAGE" "$WORK"
mkdir -p "$STAGE/boot" "$STAGE/EFI/BOOT" "$STAGE/usr/bin" "$STAGE/usr/sbin" \
         "$STAGE/usr/local/bin" "$STAGE/usr/share/lingua" "$STAGE/lingua-profiles"
chmod 0755 "$STAGE"

echo "=== 2/7 building live userspace (debootstrap trixie, network) ==="
if [[ ! -d "${WORK}/etc" ]]; then
    debootstrap --variant=minbase \
        --include=systemd,systemd-sysv,locales,udev \
        --include=iproute2,iw,wpa_supplicant,dhcpcd,curl,ca-certificates \
        --include=parted,fdisk,sfdisk,e2fsprogs,dosfstools,btrfs-progs,xfsprogs,f2fs-tools \
        --include=util-linux,mount,blkid,kmod,nano,less,procps,iputils-ping \
        --include=debootstrap,arch-install-scripts,xorriso,squashfs-tools \
        --include=xserver-xorg,xinit,x11-xserver-utils,libxft2,fontconfig \
        --include=fonts-dejavu,sudo,passwd \
        --arch="$DEB_ARCH" \
        trixie "$WORK" http://deb.debian.org/debian
fi
echo "(live userspace present: ${WORK}/etc)"

echo "=== 3/7 bundling install engines ==="
# xbps-static (Void)
if [[ ! -x "${STAGE}/usr/local/bin/xbps-install.static" ]]; then
    curl -fL -o /tmp/xbps.tar.xz "$XBPS_URL"
    rm -rf /tmp/xbps && mkdir -p /tmp/xbps
    tar -xf /tmp/xbps.tar.xz -C /tmp/xbps
    find /tmp/xbps -name 'xbps-*static' -type f -exec install -m755 {} "${STAGE}/usr/local/bin/" \; || true
fi

# nix static (NixOS installer)
if [[ ! -x "${STAGE}/usr/local/bin/nix" ]]; then
    NIX_VER="2.36.0"
    NURL=$(printf "$NIX_URL_TPL" "$NIX_VER" "$NIX_VER")
    curl -fL -o /tmp/nix.tar.xz "$NURL"
    tar -xf /tmp/nix.tar.xz -C /tmp
    mkdir -p "${STAGE}/usr/local/nix"
    cp -rv /tmp/nix-${NIX_VER}*/store/* "${STAGE}/usr/local/nix/" 2>/dev/null || true
fi

echo "=== 4/7 installing Lingua binaries + data ==="
install -m755 bin/lingua            "${STAGE}/usr/bin/lingua"
install -m755 bin/linguad            "${STAGE}/usr/sbin/linguad"
install -m755 bin/lingua-gui-demo    "${STAGE}/usr/bin/lingua-gui-demo"
install -m755 bin/lingua-gui         "${STAGE}/usr/bin/lingua-gui"
install -Dm755 scripts/iso/lingua-desktop         "${STAGE}/usr/bin/lingua-desktop"
install -Dm755 scripts/iso/lingua-desktop-session "${STAGE}/usr/bin/lingua-desktop-session"
install -m644 profiles/*.json          "${STAGE}/lingua-profiles/"

# timezone data for the country map
for f in iso3166.tab zone1970.tab; do
    if [[ -f "${WORK}/usr/share/zoneinfo/${f}" ]]; then
        install -m644 "${WORK}/usr/share/zoneinfo/${f}" "${STAGE}/usr/share/lingua/${f}"
    elif [[ -f "/usr/share/zoneinfo/${f}" ]]; then
        install -m644 "/usr/share/zoneinfo/${f}" "${STAGE}/usr/share/lingua/${f}"
    fi
done

# the live marker read by sys_is_live_iso()
touch "${STAGE}/run/lingua-live" 2>/dev/null || true
mkdir -p "${STAGE}/run"

echo "=== 5/7 kernel + Limine ==="
install -m644 "$KERNEL_IMG" "${STAGE}/boot/vmlinuz-${VERSION}"
# initramfs: keep it minimal — the kernel config builds almost everything in.
if command -v mkinitramfs >/dev/null; then
    mkinitramfs -o "${STAGE}/boot/initramfs-${VERSION}.img" 2>/dev/null || true
fi
[[ -f "${STAGE}/boot/initramfs-${VERSION}.img" ]] || {
    echo "!!! no initramfs tool — relying on all-built-in kernel config" >&2;
}

mkdir -p "${STAGE}/usr/share/limine"
if [[ ! -f "${STAGE}/usr/share/limine/limine-bios.sys" ]]; then
    curl -fL -o /tmp/limine.tar.gz "$LIMINE_URL"
    tar -xf /tmp/limine.tar.gz -C /tmp
    cp -v /tmp/limine-${LIMINE_VER}/limine-bios.sys \
          /tmp/limine-${LIMINE_VER}/limine-bios-cd.bin \
          /tmp/limine-${LIMINE_VER}/limine-uefi-cd.bin \
          "${STAGE}/usr/share/limine/"
    cp -v /tmp/limine-${LIMINE_VER}/BOOTX64.EFI "${STAGE}/EFI/BOOT/" 2>/dev/null || true
    cp -v /tmp/limine-${LIMINE_VER}/BOOTAA64.EFI "${STAGE}/EFI/BOOT/" 2>/dev/null || true
    cp -v /tmp/limine-${LIMINE_VER}/BOOTIA32.EFI "${STAGE}/EFI/BOOT/" 2>/dev/null || true
fi
# Limine must find limine-bios.sys + limine.conf at the ISO root or /boot
cp -v "${STAGE}/usr/share/limine/limine-bios.sys" "${STAGE}/boot/limine-bios.sys"

# limine.conf for the live ISO itself
cat > "${STAGE}/boot/limine.conf" <<EOF
# Lingua ${VERSION} live ISO boot config
timeout: 5
interface_branding: Lingua Installer

/Lingua Live Installer (GUI)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: quiet live root=live:LABEL=LINGUA lingua.session=gui

/Lingua Live Installer (CLI, serial console)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: live root=live:LABEL=LINGUA lingua.session=cli console=ttyS0,115200

/Lingua Live Installer (serial console)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: live root=live:LABEL=LINGUA console=ttyS0,115200
EOF
# CONFIG.md: config must be at /boot/limine.conf, root, /limine, or /boot/limine
cp -v "${STAGE}/boot/limine.conf" "${STAGE}/limine.conf"

echo "=== 6/7 packing live userspace (squashfs) ==="
# The live userspace is squashed into the stage tree; the initramfs mounts
# it at boot (live-boot style). Phase 1 keeps the ISO self-contained.
if command -v mksquashfs >/dev/null; then
    mkdir -p "${STAGE}/live"
    mksquashfs "$WORK" "${STAGE}/live/squashfs.img" \
        -e proc -e sys -e dev -e run -noappend || true
fi

echo "=== 7/7 xorriso (hybrid BIOS+UEFI ISO with Limine) ==="
# From Limine USAGE.md (v12): xorriso -as mkisofs with both cd binaries,
# then limine bios-install on the final image.
if [[ "$ARCH" == "aarch64" ]]; then
    # aarch64: UEFI-only ISO (no BIOS world on arm); EFI boot via limine-uefi-cd
    xorriso -as mkisofs -R -r -J \
        --efi-boot usr/share/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label \
        -volid "LINGUA" \
        "$STAGE" -o "$OUT_ISO"
else
    xorriso -as mkisofs -R -r -J \
        -b usr/share/limine/limine-bios-cd.bin \
        -no-emul-boot -boot-load-size 4 -boot-info-table \
        -hfsplus -apm-block-size 2048 \
        --efi-boot usr/share/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label \
        -volid "LINGUA" \
        "$STAGE" -o "$OUT_ISO"

    # BIOS stage 1/2 embedding
    if [[ -f "/tmp/limine-${LIMINE_VER}/limine-host-x86_64" ]]; then
        /tmp/limine-${LIMINE_VER}/limine-host-x86_64 bios-install "$OUT_ISO"
    elif command -v limine >/dev/null 2>&1; then
        limine bios-install "$OUT_ISO"
    else
        echo "NOTE: run 'limine bios-install ${OUT_ISO}' manually (limine-host tool)" >&2
    fi
fi

echo
echo "=== DONE ==="
ls -la "$OUT_ISO"
echo
echo "Boot it:    ./scripts/run-qemu.sh --iso ${OUT_ISO}$([[ "$ARCH" == aarch64 ]] && echo ' --arch aarch64 --uefi')"
echo "USB write:  dd if=${OUT_ISO} of=/dev/sdX bs=4M conv=fsync"
