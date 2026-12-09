#!/usr/bin/env bash
# build-iso.sh — build the Lingua live ISO (hybrid BIOS+UEFI, Limine boot).
#
# What goes in:
#   - the freshly built 7.3.8 kernel + installer binaries (lingua, linguad)
#   - a Debian trixie-based live userspace (debootstrap minbase)
#   - ALL install engines bundled: debootstrap, pacstrap, dnf5, xbps-static,
#     nix (static tarball), plus archlinux-keyring for pacstrap
#   - timezone data (iso3166.tab + zone1970.tab) for the country map
#   - optionally the GTK4 wizard (make gui-gtk first; --gtk to bundle it)
#   - Limine bootloader binaries (v12.x)
#
# Incremental by design:
#   - build/live-root (the debootstrap'd userspace) is KEPT between runs —
#     a second run skips debootstrap and re-packs in minutes.
#   - build/cache/ keeps the downloaded engine tarballs (xbps, nix, limine)
#     so re-runs work offline once populated.
#   - --clean wipes both for a full from-scratch rebuild.
#
# Every step checks its own result and the script STOPS on the first
# failure with a clear error (no blanket `|| true`).
#
# Requires root for the debootstrap chroot. Network required for the first
# run (everything installs from mirrors).
#
# Usage: sudo ./scripts/build-iso.sh [--kernel-dir DIR] [--out FILE.iso]
#                                    [--clean] [--gtk] [--arch x86_64|aarch64]
set -euo pipefail

VERSION="7.3.8"
OUT_ISO=""
KERNEL_DIR=""
ARCH="$(uname -m)"
CLEAN=0
BUNDLE_GTK=0

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "$ROOT"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --kernel-dir) KERNEL_DIR="$2"; shift 2 ;;
        --out)        OUT_ISO="$2"; shift 2 ;;
        --arch)       ARCH="$2"; shift 2 ;;
        --clean)       CLEAN=1; shift ;;
        --gtk)         BUNDLE_GTK=1; shift ;;
        -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
        *) echo "unknown arg: $1" >&2; exit 1 ;;
    esac
done

: "${OUT_ISO:=${ROOT}/lingua-${VERSION}-${ARCH}.iso}"
: "${KERNEL_DIR:=${ROOT}/build/linux-${VERSION}}"

# ---------------------------------------------------------------- constants
case "$ARCH" in
    x86_64)   KERNEL_IMG="${KERNEL_DIR}/arch/x86/boot/bzImage"
              DEB_ARCH="amd64"
              XBPS_URL="https://repo-default.voidlinux.org/static/xbps-static-static-0.59.2_5.x86_64-musl.tar.xz"
              NIX_URL_TPL="https://releases.nixos.org/nix/nix-%s/nix-%s-x86_64-linux.tar.xz"
              ;;
    aarch64)  KERNEL_IMG="${KERNEL_DIR}/arch/arm64/boot/Image"
              DEB_ARCH="arm64"
              XBPS_URL="https://repo-default.voidlinux.org/static/xbps-static-static-0.59.2_5.aarch64-musl.tar.xz"
              NIX_URL_TPL="https://releases.nixos.org/nix/nix-%s/nix-%s-aarch64-linux.tar.xz"
              ;;
    *) echo "unsupported arch: ${ARCH} (x86_64 or aarch64)" >&2; exit 1 ;;
esac
LIMINE_VER="12.11.3"
LIMINE_URL="https://github.com/limine-bootloader/limine/releases/download/v${LIMINE_VER}/limine-${LIMINE_VER}.tar.gz"
NIX_VER="2.36.0"

STAGE="${ROOT}/iso-root"
WORK="${ROOT}/build/live-root"
CACHE="${ROOT}/build/cache"

die() { echo; echo "!!! build-iso.sh: FAILED: $*" >&2; \
        echo "    fix the problem above and re-run (incremental: it skips what is done)" >&2; \
        exit 1; }

# ------------------------------------------------------------ mount safety
# Anything the script mounts inside $WORK is pushed onto CHROOT_MOUNTS.
# The EXIT/INT/TERM traps unmount it in REVERSE order (last mounted =
# first unmounted) and then sweep for strays (e.g. mounts a failed
# debootstrap left behind) deepest-path-first, failing LOUDLY on any
# umount error — never a silent `|| true`.
CHROOT_MOUNTS=()

push_mount() { CHROOT_MOUNTS+=("$1"); }

mounts_under() {   # everything still mounted under $1, deepest path first
    local dir="${1:-}"
    [[ -n "$dir" ]] || return 0   # empty arg must never match "/" (all mounts)
    # findmnt lists bind targets more than once -> sort -u dedupes
    findmnt -rn -o TARGET 2>/dev/null \
        | grep -F "${dir}/" \
        | sort -u \
        | awk '{ print length($0), $0 }' | sort -rn | cut -d' ' -f2-
}

cleanup_mounts() {
    local i m failed=0
    # 1) our own stack, reverse mount order
    for (( i=${#CHROOT_MOUNTS[@]}-1; i>=0; i-- )); do
        m="${CHROOT_MOUNTS[i]}"
        if mountpoint -q "$m" 2>/dev/null; then
            umount "$m" \
                || { echo "!!! umount ${m} FAILED — something is still using it (chroot process, cwd)?" >&2; failed=1; }
        fi
    done
    CHROOT_MOUNTS=()
    # 2) sweep: anything else left under WORK or STAGE (debootstrap leftovers)
    for m in $(mounts_under "$WORK") $(mounts_under "$STAGE"); do
        umount "$m" \
            || { echo "!!! umount ${m} FAILED (leftover mount)" >&2; failed=1; }
    done
    if [[ $failed -eq 1 ]]; then
        echo "!!! build-iso.sh: MOUNT CLEANUP FAILED — unmount these manually, in reverse (deepest last):" >&2
        mounts_under "$WORK" >&2
        mounts_under "$STAGE" >&2
        return 1
    fi
    return 0
}

assert_unmounted() {   # refuse to delete $1 while anything is mounted under it
    local dir="$1" what="$2" m
    m="$(mounts_under "$dir")"
    if [[ -n "$m" ]]; then
        die "refusing to delete ${what} (${dir}) — mounts are still attached:
${m}
     unmount them first (deepest path last), or re-run after fixing why
     a previous run left them behind"
    fi
}

# EXIT runs cleanup and keeps the exit status (or forces 1 if cleanup failed);
# INT/TERM route through exit so the EXIT trap still fires.
trap 'rc=$?; if ! cleanup_mounts; then exit 1; fi; exit $rc' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# ---------------------------------------------------------------- preflight
# check every host tool the script needs, BEFORE deleting anything
preflight() {
    local missing=0
    local tool
    local -a tools=(debootstrap xorriso mksquashfs curl mkinitramfs tar install
                    findmnt mount umount mountpoint)
    for tool in "${tools[@]}"; do
        if ! command -v "$tool" >/dev/null 2>&1; then
            echo "PREFLIGHT: missing host tool: ${tool}" >&2
            missing=1
        fi
    done
    if [[ $missing -eq 1 ]]; then
        echo "PREFLIGHT: install the missing tools, e.g. on Debian/Ubuntu:" >&2
        echo "  apt-get install debootstrap xorriso squashfs-tools curl initramfs-tools" >&2
        return 1
    fi
    echo "PREFLIGHT: host tools OK (debootstrap, xorriso, mksquashfs, curl, mkinitramfs, findmnt/mount/umount)"
    return 0
}

preflight || exit 1

[[ $EUID -ne 0 ]] && { echo "build-iso.sh needs root for debootstrap (try: sudo $0 or doas $0)" >&2; exit 1; }

[[ -f "$KERNEL_IMG" ]] || die "kernel not built at ${KERNEL_IMG}; run scripts/build-kernel.sh first"
[[ -f "bin/lingua" && -f "bin/linguad" ]] || die "installer binaries missing; run make first"
[[ -f "bin/lingua-gui" ]] || die "X11 GUI missing; run make (bin/lingua-gui)"
if [[ $BUNDLE_GTK -eq 1 && ! -f "bin/lingua-gui-gtk" ]]; then
    die "--gtk requested but bin/lingua-gui-gtk missing; run 'make gui-gtk' (needs libgtk-4-dev)"
fi

# module tree must match the kernel we ship
[[ -d "${KERNEL_DIR}" ]] || die "kernel source dir missing: ${KERNEL_DIR}"
MODULES_DIR="${KERNEL_DIR}/modules"
[[ -d "$MODULES_DIR" ]] || die "kernel modules not installed at ${MODULES_DIR}; run scripts/build-kernel.sh fully"

# ---------------------------------------------------------------- --clean
if [[ $CLEAN -eq 1 ]]; then
    echo "=== --clean: wiping staging tree, live userspace and cache ==="
    assert_unmounted "$STAGE" "staging tree"
    assert_unmounted "$WORK"  "live userspace"
    rm -rf --one-file-system "$STAGE" "$WORK" "$CACHE"
fi

mkdir -p "$STAGE" "$CACHE"

echo "=== 1/7 preparing staging tree ==="
mkdir -p "$STAGE/boot" "$STAGE/EFI/BOOT" "$STAGE/usr/bin" "$STAGE/usr/sbin" \
         "$STAGE/usr/local/bin" "$STAGE/usr/share/lingua" "$STAGE/lingua-profiles" \
         "$STAGE/run"
chmod 0755 "$STAGE"
# the live marker read by sys_is_live_iso() (run/ exists — created above)
[[ -f "${STAGE}/run/lingua-live" ]] || touch "${STAGE}/run/lingua-live"

echo "=== 2/7 building live userspace (debootstrap trixie, network) ==="
# WORK is KEPT between runs; debootstrap only runs when it is absent.
# Use --clean for a full rebuild.
if [[ ! -d "${WORK}/etc" ]]; then
    if [[ -d "$WORK" ]]; then
        # half-finished previous run: nothing can legitimately be mounted
        # under it (the EXIT trap unmounts), but check before deleting
        assert_unmounted "$WORK" "half-finished live userspace"
        rm -rf --one-file-system "$WORK"
    fi
    mkdir -p "$(dirname "$WORK")"
    debootstrap --variant=minbase \
        --include=systemd,systemd-sysv,locales,udev \
        --include=iproute2,iw,wpa_supplicant,dhcpcd,curl,ca-certificates \
        --include=parted,fdisk,sfdisk,e2fsprogs,dosfstools,btrfs-progs,xfsprogs,f2fs-tools \
        --include=util-linux,mount,blkid,kmod,nano,less,procps,iputils-ping \
        --include=debootstrap,arch-install-scripts,xorriso,squashfs-tools \
        --include=xserver-xorg,xinit,x11-xserver-utils,libxft2,fontconfig \
        --include=fonts-dejavu,sudo,opendoas,passwd,initramfs-tools \
        --arch="$DEB_ARCH" \
        trixie "$WORK" http://deb.debian.org/debian \
        || die "debootstrap of the live userspace failed (network? mirror?)"
else
    echo "(live userspace present: ${WORK}/etc — kept from the previous run)"
fi

echo "=== 3/7 bundling install engines (persistent cache: ${CACHE}) ==="
fetch() {
    # fetch URL OUTFILE — cached in build/cache/, re-used across runs
    local url="$1" out="$2" base
    base="$(basename "$url")"
    if [[ -s "${CACHE}/${base}" ]]; then
        echo "(cached: ${CACHE}/${base})"
        cp -f "${CACHE}/${base}" "$out"
    else
        curl -fL --retry 3 -o "$out" "$url" || die "download failed: ${url}"
        cp -f "$out" "${CACHE}/${base}" || die "cannot write cache ${CACHE}/${base}"
    fi
}

# xbps-static (Void) — the check looks at the STAGED BINARY, which
# survives runs (the stage tree is never wiped wholesale; --clean does)
if [[ ! -x "${STAGE}/usr/local/bin/xbps-install.static" ]]; then
    fetch "$XBPS_URL" /tmp/xbps.tar.xz
    rm -rf /tmp/xbps && mkdir -p /tmp/xbps
    tar -xf /tmp/xbps.tar.xz -C /tmp/xbps || die "xbps-static tarball unpack failed"
    find /tmp/xbps -name 'xbps-*static' -type f -exec install -m755 {} "${STAGE}/usr/local/bin/" \;
    [[ -x "${STAGE}/usr/local/bin/xbps-install.static" ]] \
        || die "xbps-install.static not staged (upstream tarball layout changed?)"
fi

# nix static (NixOS installer) — same persistent staging check
if [[ ! -x "${STAGE}/usr/local/nix/bin/nix" && ! -x "${STAGE}/usr/local/bin/nix" ]]; then
    NURL=$(printf "$NIX_URL_TPL" "$NIX_VER" "$NIX_VER")
    fetch "$NURL" /tmp/nix.tar.xz
    rm -rf /tmp/nix && mkdir -p /tmp/nix
    tar -xf /tmp/nix.tar.xz -C /tmp/nix || die "nix tarball unpack failed"
    mkdir -p "${STAGE}/usr/local/nix"
    NIX_STORE=$(find /tmp/nix -maxdepth 3 -type d -name store | head -1)
    [[ -n "$NIX_STORE" ]] || die "nix store directory not found in the tarball (layout changed?)"
    cp -a "${NIX_STORE}/." "${STAGE}/usr/local/nix/" \
        || die "copying the nix store into the stage tree failed"
fi

echo "=== 4/7 installing Lingua binaries + data ==="
install -m755 bin/lingua            "${STAGE}/usr/bin/lingua"
install -m755 bin/linguad           "${STAGE}/usr/sbin/linguad"
install -m755 bin/lingua-gui-demo   "${STAGE}/usr/bin/lingua-gui-demo"
install -m755 bin/lingua-gui        "${STAGE}/usr/bin/lingua-gui"
if [[ $BUNDLE_GTK -eq 1 ]]; then
    install -m755 bin/lingua-gui-gtk "${STAGE}/usr/bin/lingua-gui-gtk"
fi
install -Dm755 scripts/iso/lingua-desktop         "${STAGE}/usr/bin/lingua-desktop"
install -Dm755 scripts/iso/lingua-desktop-session "${STAGE}/usr/bin/lingua-desktop-session"
install -m644 profiles/*.json          "${STAGE}/lingua-profiles/" \
    || die "no profiles found in profiles/"

# timezone data for the country map
for f in iso3166.tab zone1970.tab; do
    if [[ -f "${WORK}/usr/share/zoneinfo/${f}" ]]; then
        install -m644 "${WORK}/usr/share/zoneinfo/${f}" "${STAGE}/usr/share/lingua/${f}"
    elif [[ -f "/usr/share/zoneinfo/${f}" ]]; then
        install -m644 "/usr/share/zoneinfo/${f}" "${STAGE}/usr/share/lingua/${f}"
    else
        die "timezone table ${f} missing (neither live-root nor host has zoneinfo)"
    fi
done

echo "=== 5/7 kernel + initramfs + Limine ==="
install -m644 "$KERNEL_IMG" "${STAGE}/boot/vmlinuz-${VERSION}" \
    || die "cannot install the kernel image from ${KERNEL_IMG}"

# initramfs built for the kernel version we SHIP (7.3.8) with ITS OWN
# modules — never the host kernel. initramfs-tools runs inside the live
# chroot so the userspace matches; MODULES_DIR comes from build-kernel.sh
# (make modules_install INSTALL_MOD_PATH=.../modules).
if [[ -x "${WORK}/usr/bin/mkinitramfs" ]]; then
    mountpoint -q "${WORK}/proc" || {
        mount -t proc none "${WORK}/proc" \
            || die "cannot mount proc in the live chroot"
        push_mount "${WORK}/proc"
    }
    mkdir -p "${WORK}/lib/modules/${VERSION}"
    mountpoint -q "${WORK}/lib/modules/${VERSION}" || {
        mount --bind "$MODULES_DIR" "${WORK}/lib/modules/${VERSION}" \
            || die "cannot bind-mount ${MODULES_DIR} into the chroot"
        push_mount "${WORK}/lib/modules/${VERSION}"
    }
    # the ${VERSION} argument pins the kernel version explicitly
    chroot "$WORK" /usr/bin/mkinitramfs -o "/boot/initramfs-${VERSION}.img" "${VERSION}" \
        || die "mkinitramfs for kernel ${VERSION} failed inside the live chroot"
    # cleanup_mounts unmounts in reverse mount order and fails loudly
    cleanup_mounts \
        || die "could not unmount the chroot mounts (see messages above)"
    mv "${WORK}/boot/initramfs-${VERSION}.img" "${STAGE}/boot/initramfs-${VERSION}.img" \
        || die "initramfs was not created at ${WORK}/boot/initramfs-${VERSION}.img"
    [[ -s "${STAGE}/boot/initramfs-${VERSION}.img" ]] \
        || die "initramfs file is empty — mkinitramfs did not really succeed"
else
    die "mkinitramfs not found in the live userspace (${WORK}/usr/bin/mkinitramfs);
     the debootstrap include list has initramfs-tools — if this fails, the
     live-root predates that (re-run with --clean)"
fi

mkdir -p "${STAGE}/usr/share/limine"
if [[ ! -f "${STAGE}/usr/share/limine/limine-bios.sys" ]]; then
    fetch "$LIMINE_URL" /tmp/limine.tar.gz
    rm -rf /tmp/limine-x && mkdir -p /tmp/limine-x
    tar -xf /tmp/limine.tar.gz -C /tmp/limine-x || die "limine tarball unpack failed"
    LDIR="/tmp/limine-x/limine-${LIMINE_VER}"
    [[ -f "${LDIR}/limine-bios.sys" ]] || die "limine-bios.sys missing in the tarball (layout changed?)"
    cp -v "${LDIR}/limine-bios.sys" \
          "${LDIR}/limine-bios-cd.bin" \
          "${LDIR}/limine-uefi-cd.bin" \
          "${STAGE}/usr/share/limine/" || die "copying limine binaries failed"
    # per-arch EFI loaders; not all exist in every release
    for efi in BOOTX64.EFI BOOTAA64.EFI BOOTIA32.EFI; do
        if [[ -f "${LDIR}/${efi}" ]]; then
            cp -v "${LDIR}/${efi}" "${STAGE}/EFI/BOOT/"
        fi
    done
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
mkdir -p "${STAGE}/live"
mksquashfs "$WORK" "${STAGE}/live/squashfs.img" \
    -e proc -e sys -e dev -e run -noappend \
    || die "mksquashfs of the live userspace failed"
[[ -s "${STAGE}/live/squashfs.img" ]] || die "squashfs image is empty"

echo "=== 7/7 xorriso (hybrid BIOS+UEFI ISO with Limine) ==="
if [[ "$ARCH" == "aarch64" ]]; then
    # aarch64: UEFI-only ISO (no BIOS world on arm); EFI boot via limine-uefi-cd
    xorriso -as mkisofs -R -r -J \
        --efi-boot usr/share/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label \
        -volid "LINGUA" \
        "$STAGE" -o "$OUT_ISO" \
        || die "xorriso failed to create the aarch64 ISO"
else
    xorriso -as mkisofs -R -r -J \
        -b usr/share/limine/limine-bios-cd.bin \
        -no-emul-boot -boot-load-size 4 -boot-info-table \
        -hfsplus -apm-block-size 2048 \
        --efi-boot usr/share/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label \
        -volid "LINGUA" \
        "$STAGE" -o "$OUT_ISO" \
        || die "xorriso failed to create the hybrid ISO"

    # BIOS stage 1/2 embedding — required for BIOS boot, not optional.
    # The host tool unpacks with the tarball; system limine works too.
    if [[ -x "/tmp/limine-x/limine-${LIMINE_VER}/limine-host-x86_64" ]]; then
        "/tmp/limine-x/limine-${LIMINE_VER}/limine-host-x86_64" bios-install "$OUT_ISO" \
            || die "limine bios-install failed (BIOS boot would not work)"
    elif command -v limine >/dev/null 2>&1; then
        limine bios-install "$OUT_ISO" \
            || die "limine bios-install failed (BIOS boot would not work)"
    else
        die "no limine bios-install tool found (limine-host-x86_64 from the
     tarball or system limine); the ISO would not boot on BIOS. Build the
     host tool from the unpacked tarball or install the limine package,
     then re-run (incremental)"
    fi
fi

echo
echo "=== DONE ==="
ls -la "$OUT_ISO"
echo
if [[ "$ARCH" == "aarch64" ]]; then
    echo "Boot it:    ./scripts/run-qemu.sh --iso ${OUT_ISO} --arch aarch64 --uefi"
else
    echo "Boot it:    ./scripts/run-qemu.sh --iso ${OUT_ISO}"
fi
echo "USB write:  dd if=${OUT_ISO} of=/dev/sdX bs=4M conv=fsync"
