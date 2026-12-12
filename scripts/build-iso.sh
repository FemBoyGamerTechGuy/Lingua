#!/usr/bin/env bash
# build-iso.sh — build the Lingua live ISO (hybrid BIOS+UEFI, Limine boot).
#
# What goes in:
#   - the freshly built 7.3.8 kernel + installer binaries (lingua, linguad)
#   - a Debian trixie-based live userspace (debootstrap minbase + live-boot)
#   - ALL install engines bundled: debootstrap, pacstrap, dnf5, xbps-static,
#     nix (static tarball), plus archlinux-keyring for pacstrap
#   - timezone data (iso3166.tab + zone1970.tab) for the country map
#   - optionally the GTK4 wizard (make gui-gtk first; --gtk to bundle it)
#   - Limine bootloader built FROM SOURCE (v12 tarballs are source-only)
#
# Live boot layout (live-boot, not dracut):
#   /boot/vmlinuz + /boot/initramfs.img  — kernel + live-boot initramfs
#   /live/filesystem.squashfs            — the whole live root, INCLUDING
#     the installer binaries, engines and the Nix store (compressed)
#   cmdline: boot=live  (live-boot scans block devices for /live/*.squashfs;
#     it does NOT understand dracut's root=live:LABEL=...)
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
#                                    [--clean] [--gtk] [--firmware]
#                                    [--arch x86_64|aarch64]
set -euo pipefail

VERSION="7.3.8"
OUT_ISO=""
KERNEL_DIR=""
ARCH="$(uname -m)"
CLEAN=0
BUNDLE_GTK=0
BUNDLE_FIRMWARE=0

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
        --firmware)    BUNDLE_FIRMWARE=1; shift ;;
        -h|--help) sed -n '2,33p' "$0"; exit 0 ;;
        *) echo "unknown arg: $1" >&2; exit 1 ;;
    esac
done

: "${OUT_ISO:=${ROOT}/lingua-${VERSION}-${ARCH}.iso}"
: "${KERNEL_DIR:=${ROOT}/build/linux-${VERSION}}"

# ---------------------------------------------------------------- constants
case "$ARCH" in
    x86_64)   KERNEL_IMG="${KERNEL_DIR}/arch/x86/boot/bzImage"
              DEB_ARCH="amd64"
              XBPS_ARCH="x86_64"
              XBPS_URL="https://repo-default.voidlinux.org/static/xbps-static-latest.x86_64-musl.tar.xz"
              NIX_URL_TPL="https://releases.nixos.org/nix/nix-%s/nix-%s-x86_64-linux.tar.xz"
              ;;
    aarch64)  KERNEL_IMG="${KERNEL_DIR}/arch/arm64/boot/Image"
              DEB_ARCH="arm64"
              XBPS_ARCH="aarch64"
              XBPS_URL="https://repo-default.voidlinux.org/static/xbps-static-latest.aarch64-musl.tar.xz"
              NIX_URL_TPL="https://releases.nixos.org/nix/nix-%s/nix-%s-aarch64-linux.tar.xz"
              ;;
    *) echo "unsupported arch: ${ARCH} (x86_64 or aarch64)" >&2; exit 1 ;;
esac
LIMINE_VER="12.11.3"
LIMINE_URL="https://github.com/limine-bootloader/limine/releases/download/v${LIMINE_VER}/limine-${LIMINE_VER}.tar.gz"
NIX_VER="2.36.0"
KERNEL_URL="https://cdn.kernel.org/pub/linux/kernel/v${VERSION%%.*}.x/linux-${VERSION}.tar.xz"
MIRROR="http://deb.debian.org/debian"

STAGE="${ROOT}/iso-root"
WORK="${ROOT}/build/live-root"
CACHE="${ROOT}/build/cache"
LIMINE_BIN="${CACHE}/limine-${LIMINE_VER}"   # built-from-source bin/ dir, cached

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

# fix_ownership — running under sudo/doas leaves root-owned outputs that
# break later non-root commands (git, re-runs, mksquashfs cache reuse).
# Hand the tree back to the invoking user at the end AND on failure.
fix_ownership() {
    local user="${SUDO_USER:-${DOAS_USER:-}}"
    [[ -n "$user" ]] || return 0
    local uid gid
    uid="$(id -u "$user" 2>/dev/null)" || return 0
    gid="$(id -g "$user" 2>/dev/null)" || return 0
    [[ "$uid" -eq 0 ]] && return 0   # don't chown to root uselessly
    chown -R "$uid:$gid" "$STAGE" "$WORK" "$CACHE" "$(dirname "$OUT_ISO")" \
        2>/dev/null || true
    [[ -f "$OUT_ISO" ]] && chown "$uid:$gid" "$OUT_ISO" 2>/dev/null || true
    return 0
}

# EXIT runs cleanup and keeps the exit status (or forces 1 if cleanup failed);
# INT/TERM route through exit so the EXIT trap still fires.
trap 'rc=$?; if ! cleanup_mounts; then exit 1; fi; fix_ownership; exit $rc' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# ---------------------------------------------------------------- preflight
# check every host tool the script needs, BEFORE deleting or building anything
preflight() {
    local missing=0
    local tool
    local -a tools=(debootstrap xorriso mksquashfs unsquashfs lsinitramfs
                    curl tar install
                    findmnt mount umount mountpoint
                    clang lld llvm-objcopy nasm mtools make)
    for tool in "${tools[@]}"; do
        if ! command -v "$tool" >/dev/null 2>&1; then
            echo "PREFLIGHT: missing host tool: ${tool}" >&2
            missing=1
        fi
    done
    # mkinitramfs lives in /usr/sbin on Debian — often NOT in a sudoer's PATH
    if ! command -v mkinitramfs >/dev/null 2>&1 \
       && [[ ! -x /usr/sbin/mkinitramfs && ! -x /sbin/mkinitramfs ]]; then
        echo "PREFLIGHT: mkinitramfs not found (looked in PATH, /usr/sbin, /sbin)" >&2
        missing=1
    fi
    if [[ $missing -eq 1 ]]; then
        echo "PREFLIGHT: install the missing tools, e.g. on Debian/Ubuntu:" >&2
        echo "  apt install debootstrap xorriso squashfs-tools curl initramfs-tools clang lld llvm nasm mtools make" >&2
        return 1
    fi
    echo "PREFLIGHT: host tools OK (debootstrap, xorriso, mksquashfs, curl, mkinitramfs,"
    echo "           clang/lld/llvm/nasm/mtools for the Limine build, findmnt/mount/umount)"
    return 0
}

# check_url URL NAME — HEAD/GET probe so a 404 shows up in seconds, not
# 20 minutes into the build (B10). -L follows redirects; GitHub release
# assets redirect to objects.githubusercontent.com.
check_url() {
    local url="$1" name="$2" code
    code="$(curl -s -o /dev/null -w '%{http_code}' -I -L --max-time 20 "$url" || true)"
    if [[ "$code" != "200" && "$code" != "301" && "$code" != "302" ]]; then
        echo "PREFLIGHT: download URL is not reachable (HTTP ${code}): ${name}" >&2
        echo "           ${url}" >&2
        return 1
    fi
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
[[ -f "${MODULES_DIR}/modules.dep" ]] || die "modules.dep missing in ${MODULES_DIR}; re-run scripts/build-kernel.sh (it now installs modules)"

# URL preflight (B10): fail FAST on a dead mirror/tarball before the slow steps.
# Anything already in the cache is skipped (offline re-runs must keep working).
echo "=== preflight: checking download URLs (skipped when cached) ==="
url_ok=1
[[ -s "${CACHE}/$(basename "$KERNEL_URL")" ]] || check_url "$KERNEL_URL" "kernel tarball" || url_ok=0
[[ -s "${CACHE}/$(basename "$XBPS_URL")" ]] || check_url "$XBPS_URL" "xbps-static" || url_ok=0
NURL_CHECK="$(printf "$NIX_URL_TPL" "$NIX_VER" "$NIX_VER")"
[[ -s "${CACHE}/$(basename "$NURL_CHECK")" ]] || check_url "$NURL_CHECK" "nix tarball" || url_ok=0
if [[ ! -d "${LIMINE_BIN}" ]]; then
    check_url "$LIMINE_URL" "limine tarball" || url_ok=0
fi
[[ $url_ok -eq 1 ]] || die "one or more download URLs are dead (see above); fix them in scripts/build-iso.sh"
if [[ ! -d "${WORK}/etc" ]]; then
    check_url "${MIRROR}/dists/trixie/Release" "debian mirror" || die "debian mirror not reachable (${MIRROR})"
fi

# ---------------------------------------------------------------- --clean
if [[ $CLEAN -eq 1 ]]; then
    echo "=== --clean: wiping staging tree, live userspace and cache ==="
    assert_unmounted "$STAGE" "staging tree"
    assert_unmounted "$WORK"  "live userspace"
    rm -rf --one-file-system "$STAGE" "$WORK" "$CACHE"
fi

mkdir -p "$STAGE" "$CACHE"

echo "=== 1/7 preparing staging tree ==="
mkdir -p "$STAGE/boot" "$STAGE/EFI/BOOT" "$STAGE/lingua-profiles" "$STAGE/live"
chmod 0755 "$STAGE"
# NOTE: no run/ marker here — /run is tmpfs at boot; a file baked into
# iso-root/run would never be seen. The live marker is created AT BOOT by
# the lingua-live-marker systemd unit shipped inside the squashfs (B3).

# ------------------------------------------------------- live root packages
# KEEP THIS AS ONE --include= LIST. debootstrap's --include ASSIGNS
# ADDITIONAL; it does not append (verified in debootstrap 1.0.141:
# `ADDITIONAL="$2"`). Six separate --include flags silently installed only
# the last six packages — live-boot was never in the live root, so /init
# could not source /scripts/live and PID 1 died in initramfs
# ("Attempted to kill init! exitcode=0x00000200").
#
# Names are audited against the trixie archive: wpa_supplicant is Debian's
# wpasupplicant; blkid and sfdisk are not packages (util-linux and fdisk
# provide the binaries); live-boot-initramfs-tools is listed explicitly
# because it is the package that actually ships /scripts/live.
LIVE_PACKAGES=(
    systemd systemd-sysv locales udev live-boot live-boot-initramfs-tools
    iproute2 iw wpasupplicant dhcpcd curl ca-certificates
    parted fdisk e2fsprogs dosfstools btrfs-progs xfsprogs f2fs-tools
    util-linux mount kmod nano less procps iputils-ping
    debootstrap arch-install-scripts xorriso squashfs-tools
    xserver-xorg xinit x11-xserver-utils libxft2 fontconfig
    fonts-dejavu sudo opendoas passwd initramfs-tools
)
# --gtk: lingua-gui-gtk links libgtk-4.so.1, which the minbase live root
# does not have. Installing the runtime package (and its deps: theme,
# icons, mime data, pango/cairo/gdk-pixbuf...) is what makes the wizard
# actually start; the binary alone fails with "error while loading shared
# libraries: libgtk-4.so.1" on the live medium.
#
# dbus is NOT optional: dconf-service (pulled by libgtk-4-common) depends
# on default-dbus-session-bus|dbus-session-bus, and debootstrap's resolver
# does not pick the `dbus` provider for a virtual package — without it the
# base-package configuration fails and the whole debootstrap aborts.
# dbus-x11 gives startx/dbus-launch a real session bus for dconf settings.
if [[ $BUNDLE_GTK -eq 1 ]]; then
    LIVE_PACKAGES+=(libgtk-4-1)
    LIVE_PACKAGES+=(dbus dbus-x11)
fi
LIVE_PACKAGES_CSV="$(IFS=,; echo "${LIVE_PACKAGES[*]}")"

# ensure_live_packages — WORK is kept between runs, so a root built before
# the include fix (or interrupted mid-debootstrap) must heal instead of
# silently producing another unbootable ISO. Installing only the missing
# packages is far cheaper than a fresh debootstrap.
ensure_live_packages() {
    local pkg
    local -a missing=()
    for pkg in "${LIVE_PACKAGES[@]}"; do
        chroot "$WORK" dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null \
            | grep -q 'install ok installed' || missing+=("$pkg")
    done
    if [[ ${#missing[@]} -eq 0 ]]; then
        echo "(live root has all ${#LIVE_PACKAGES[@]} required packages)"
        return 0
    fi
    echo "    live root is missing ${#missing[@]} required package(s) — installing them:"
    printf '      %s\n' "${missing[@]}"
    chroot "$WORK" env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
        DEBIAN_FRONTEND=noninteractive apt-get -y update \
        || die "apt-get update inside the live root failed (network needed to repair it)"
    # A previous debootstrap may have died mid-configuration (e.g. a
    # package postinst needing dbus): apt then refuses new installs with
    # "unmet dependencies ... not going to be installed". Configure the
    # pending packages and pull their missing hard deps first.
    chroot "$WORK" env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
        DEBIAN_FRONTEND=noninteractive apt-get -y --no-install-recommends --fix-broken install \
        || die "cannot repair the kept live root (apt --fix-broken install failed)"
    chroot "$WORK" env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
        DEBIAN_FRONTEND=noninteractive apt-get -y --no-install-recommends install "${missing[@]}" \
        || die "installing the missing live-root packages failed (network/mirror?)"
}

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
    # components: main by default; --firmware adds non-free-firmware
    # (real-hardware WiFi/GPU firmware — NOT needed for QEMU).
    # NOTE: debootstrap has NO short -c option (verified in its source:
    # unknown -* args hit "unrecognized or invalid option") — only the
    # documented --components=A,B form.
    COMPONENTS="main"
    if [[ $BUNDLE_FIRMWARE -eq 1 ]]; then
        COMPONENTS="main,non-free-firmware"
    fi
    debootstrap --variant=minbase \
        --components="$COMPONENTS" \
        --include="$LIVE_PACKAGES_CSV" \
        --arch="$DEB_ARCH" \
        trixie "$WORK" "$MIRROR" \
        || die "debootstrap of the live userspace failed (network? mirror?)"
    if [[ $BUNDLE_FIRMWARE -eq 1 ]]; then
        # firmware needs the components ACTIVE in sources.list too, not
        # just at debootstrap time (the live system may apt-get later)
        if ! grep -q non-free-firmware "$WORK/etc/apt/sources.list" 2>/dev/null; then
            echo "deb ${MIRROR} trixie non-free-firmware" >> "$WORK/etc/apt/sources.list"
        fi
        chroot "$WORK" apt-get -y update \
            || die "apt update with non-free-firmware failed"
        chroot "$WORK" apt-get -y install \
            firmware-linux-free firmware-misc-nonfree firmware-realtek firmware-iwlwifi \
            || die "firmware packages install failed (--firmware)"
    fi
else
    echo "(live userspace present: ${WORK}/etc — kept from the previous run)"
    if [[ $BUNDLE_FIRMWARE -eq 1 && ! -d "${WORK}/lib/firmware/iwlwifi" ]]; then
        echo "(--firmware requested but the live-root predates it: run with --clean to rebuild with firmware)"
    fi
fi
ensure_live_packages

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

# xbps-static (Void) — installed into the LIVE ROOT (B2: everything the
# installer needs at runtime lives inside the squashfs). Cached in build/cache.
if [[ ! -x "${WORK}/usr/local/bin/xbps-install.static" ]]; then
    fetch "$XBPS_URL" /tmp/xbps.tar.xz
    rm -rf /tmp/xbps && mkdir -p /tmp/xbps
    tar -xf /tmp/xbps.tar.xz -C /tmp/xbps || die "xbps-static tarball unpack failed"
    find /tmp/xbps -name 'xbps-*static' -type f -exec install -m755 {} "${WORK}/usr/local/bin/" \;
    [[ -x "${WORK}/usr/local/bin/xbps-install.static" ]] \
        || die "xbps-install.static not staged (upstream tarball layout changed?)"
else
    echo "(xbps-static already in the live root)"
fi

# nix static (NixOS installer) — the WHOLE /nix/store (~270 MB) goes into
# the live root so it is compressed inside the squashfs (B2), not loose on
# the ISO where it would waste uncompressed space and break live-boot's
# read-only model.
NIX_ROOT="${WORK}/nix"
if [[ ! -x "${NIX_ROOT}/store/.xdg-portable" && ! -d "${NIX_ROOT}/store" ]]; then
    NURL=$(printf "$NIX_URL_TPL" "$NIX_VER" "$NIX_VER")
    fetch "$NURL" /tmp/nix.tar.xz
    rm -rf /tmp/nix && mkdir -p /tmp/nix
    tar -xf /tmp/nix.tar.xz -C /tmp/nix || die "nix tarball unpack failed"
    NIX_STORE=$(find /tmp/nix -maxdepth 3 -type d -name store | head -1)
    [[ -n "$NIX_STORE" ]] || die "nix store directory not found in the tarball (layout changed?)"
    mkdir -p "${NIX_ROOT}"
    cp -a "${NIX_STORE}/." "${NIX_ROOT}/" \
        || die "copying the nix store into the live root failed"
else
    echo "(nix store already in the live root)"
fi

echo "=== 4/7 installing Lingua binaries, profiles + live-session units ==="
# EVERYTHING the installer needs at runtime is installed into the LIVE
# ROOT (B2): binaries, the desktop session scripts, systemd units,
# profiles, timezone data. The squashfs is the single source of truth.
install -m755 bin/lingua            "${WORK}/usr/bin/lingua"
install -m755 bin/linguad           "${WORK}/usr/sbin/linguad"
install -m755 bin/lingua-gui-demo   "${WORK}/usr/bin/lingua-gui-demo"
install -m755 bin/lingua-gui        "${WORK}/usr/bin/lingua-gui"
if [[ $BUNDLE_GTK -eq 1 ]]; then
    install -m755 bin/lingua-gui-gtk "${WORK}/usr/bin/lingua-gui-gtk"
fi
install -Dm755 scripts/iso/lingua-desktop         "${WORK}/usr/bin/lingua-desktop"
install -Dm755 scripts/iso/lingua-desktop-session "${WORK}/usr/bin/lingua-desktop-session"
install -Dm755 scripts/iso/lingua-live-marker    "${WORK}/usr/lib/lingua/lingua-live-marker"
install -Dm755 scripts/iso/lingua-session         "${WORK}/usr/lib/lingua/lingua-session"

# profiles: on the medium at /lingua-profiles (kept for the docs/UX) AND
# inside the squashfs where the runtime default expects them
install -d "${WORK}/usr/share/lingua-profiles"
install -m644 profiles/*.json "${WORK}/usr/share/lingua-profiles/" \
    || die "no profiles found in profiles/"
install -d "${STAGE}/lingua-profiles"
install -m644 profiles/*.json "${STAGE}/lingua-profiles/"

# --- systemd units for the live session (B3 + B4) ---
# (a) live marker: /run is tmpfs — create /run/lingua-live and
#     /run/lingua-live-device AT BOOT, never in the image.
install -d "${WORK}/etc/systemd/system/getty@tty1.service.d" \
            "${WORK}/etc/systemd/system/serial-getty@ttyS0.service.d" \
            "${WORK}/etc/systemd/system/getty.target.wants"
cat > "${WORK}/etc/systemd/system/lingua-live-marker.service" <<'EOF'
[Unit]
Description=Lingua live marker (/run/lingua-live + boot device for the installer)
After=local-fs.target
# live-boot (Debian 13, 1:20250815) mounts the writable overlay at
# /run/live/overlay; older releases used /run/overlay. Either one proves
# we are the live system.
#
# Careful: "|" marks a TRIGGER condition (all trigger conditions are
# ORed; plain conditions are still ANDed). BOTH lines need the prefix —
# with only the second one prefixed, systemd ANDs them, fails the unit
# and silently skips the marker (real boot run, 2026-12-10). A skipped
# marker also leaves /run/lingua-live-device missing, so the installer
# could offer the live medium itself as an install target.
ConditionPathExists=|/run/live/overlay
ConditionPathExists=|/run/overlay

[Service]
Type=oneshot
ExecStart=/usr/lib/lingua/lingua-live-marker
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
EOF
ln -sfn ../lingua-live-marker.service \
    "${WORK}/etc/systemd/system/multi-user.target.wants/lingua-live-marker.service"

# (b) the privileged backend as soon as the live system is up
cat > "${WORK}/etc/systemd/system/linguad.service" <<'EOF'
[Unit]
Description=Lingua installer backend (privileged IPC daemon)
After=lingua-live-marker.service network.target
Requires=lingua-live-marker.service

[Service]
Type=simple
ExecStart=/usr/sbin/linguad
Restart=on-failure
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF
ln -sfn ../linguad.service \
    "${WORK}/etc/systemd/system/multi-user.target.wants/linguad.service"

# (c) session selector: reads lingua.session=gui|cli from /proc/cmdline
cat > "${WORK}/etc/systemd/system/lingua-session.service" <<'EOF'
[Unit]
Description=Lingua live session (GUI on tty1 / CLI on serial)
After=linguad.service getty@tty1.service
Requires=linguad.service
# The unit owns tty1. Without this, getty@tty1 restarts and its tty
# reset SIGHUPs startx right after boot (the GUI randomly "never starts").
Conflicts=getty@tty1.service

[Service]
Type=simple
ExecStart=/usr/lib/lingua/lingua-session
Restart=no
StandardInput=tty
# stdout/stderr MUST be the tty: with "inherit" the CLI installer writes
# its prompts to the journal and the QEMU window shows a blank tty1.
StandardOutput=tty
StandardError=tty
TTYPath=/dev/tty1
TTYReset=yes
TTYVHangup=yes

[Install]
WantedBy=multi-user.target
EOF
ln -sfn ../lingua-session.service \
    "${WORK}/etc/systemd/system/multi-user.target.wants/lingua-session.service"

# (d) autologin on tty1 and on the serial console — both drop to
#     root's shell (the live system IS the installer; the wizard drops
#     privileges itself). getty override units are the clean way.
cat > "${WORK}/etc/systemd/system/getty@tty1.service.d/autologin.conf" <<'EOF'
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin root --noclear %I
Type=idle
EOF
cat > "${WORK}/etc/systemd/system/serial-getty@ttyS0.service.d/autologin.conf" <<'EOF'
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin root 115200 %I
Type=idle
EOF

# root's shell on the live system starts the session once (the unit also
# starts it, but the serial console needs the explicit entry point)
cat > "${WORK}/root/.profile" <<'EOF'
# Lingua live session — started once on first interactive shell (tty1
# gets the GUI via the lingua-session unit; a serial login always gets
# the CLI, never a second X server fighting over display :0/vt1)
if [ -x /usr/lib/lingua/lingua-session ] && [ "${LINGUA_SESSION_STARTED:-}" != "1" ]; then
    LINGUA_SESSION_STARTED=1 export LINGUA_SESSION_STARTED
    if [ "$(tty)" = "/dev/tty1" ]; then
        :   # tty1 is owned by the lingua-session unit (GUI)
    else
        /usr/lib/lingua/lingua-session cli
    fi
fi
EOF
chmod 0644 "${WORK}/root/.profile"

# timezone data for the country map (inside the squashfs)
for f in iso3166.tab zone1970.tab; do
    if [[ -f "${WORK}/usr/share/zoneinfo/${f}" ]]; then
        install -Dm644 "${WORK}/usr/share/zoneinfo/${f}" "${WORK}/usr/share/lingua/${f}"
    elif [[ -f "/usr/share/zoneinfo/${f}" ]]; then
        install -Dm644 "/usr/share/zoneinfo/${f}" "${WORK}/usr/share/lingua/${f}"
    else
        die "timezone table ${f} missing (neither live-root nor host has zoneinfo)"
    fi
done

echo "=== 5/7 kernel + live-boot initramfs + Limine (built from source) ==="
install -m644 "$KERNEL_IMG" "${STAGE}/boot/vmlinuz-${VERSION}" \
    || die "cannot install the kernel image from ${KERNEL_IMG}"

# initramfs built for the kernel version we SHIP (7.3.8) with ITS OWN
# modules — never the host kernel. initramfs-tools + live-boot run inside
# the live chroot so the userspace matches; MODULES_DIR comes from
# build-kernel.sh (make modules_install INSTALL_MOD_PATH=.../modules).
# mkinitramfs lives in /usr/sbin on Debian — PATH inside the chroot
# normally includes it for root; call it via an explicit sbin-safe PATH (A1).
MKINITRAMFS=""
if [[ -x "${WORK}/usr/sbin/mkinitramfs" ]]; then MKINITRAMFS="/usr/sbin/mkinitramfs"
elif [[ -x "${WORK}/sbin/mkinitramfs" ]]; then MKINITRAMFS="/sbin/mkinitramfs"
elif [[ -x "${WORK}/usr/bin/mkinitramfs" ]]; then MKINITRAMFS="/usr/bin/mkinitramfs"
else
    die "mkinitramfs not found in the live userspace (looked in /usr/sbin,
     /sbin, /usr/bin under ${WORK}); the debootstrap include list has
     initramfs-tools — if this fails, the live-root predates that
     (re-run with --clean)"
fi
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
# the ${VERSION} argument pins the kernel version explicitly; PATH
# guarantees /usr/sbin is looked up (mkinitramfs, depmod...)
chroot "$WORK" env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    "$MKINITRAMFS" -o "/boot/initramfs-${VERSION}.img" "${VERSION}" \
    || die "mkinitramfs for kernel ${VERSION} failed inside the live chroot"
cleanup_mounts \
    || die "could not unmount the chroot mounts (see messages above)"
mv "${WORK}/boot/initramfs-${VERSION}.img" "${STAGE}/boot/initramfs-${VERSION}.img" \
    || die "initramfs was not created at ${WORK}/boot/initramfs-${VERSION}.img"
[[ -s "${STAGE}/boot/initramfs-${VERSION}.img" ]] \
    || die "initramfs file is empty — mkinitramfs did not really succeed"

# Hard guard against the 2026-12-10 boot panic: initramfs-tools' /init
# sources /scripts/live right after init-premount. If live-boot's backend
# package is absent, dash aborts PID 1 with status 2 and the kernel panics
# ("Attempted to kill init! exitcode=0x00000200"). Catch it HERE, not on
# the user's first boot.
INITRAMFS_LIST="$(lsinitramfs "${STAGE}/boot/initramfs-${VERSION}.img")" \
    || die "cannot list the built initramfs (lsinitramfs failed)"
grep -qx 'scripts/live' <<<"$INITRAMFS_LIST" \
    || die "initramfs has no /scripts/live — live-boot-initramfs-tools is missing from the live root; live boot would panic in initramfs"
grep -qx 'usr/lib/live/boot/9990-main.sh' <<<"$INITRAMFS_LIST" \
    || die "initramfs has no live-boot payload (/usr/lib/live/boot) — the live-boot initramfs hook did not run"

# --- Limine: BUILD FROM SOURCE (A5) --------------------------------------
# limine-12.x release tarballs contain ONLY source (the prebuilt-binary
# branches stop at v9). Build the ports we need for the ISO and cache the
# binaries in build/cache/limine-<ver>/ so re-runs skip the build.
if [[ ! -x "${LIMINE_BIN}/limine" || ! -f "${LIMINE_BIN}/limine-bios.sys" ]]; then
    fetch "$LIMINE_URL" /tmp/limine.tar.gz
    rm -rf /tmp/limine-src && mkdir -p /tmp/limine-src
    tar -xf /tmp/limine.tar.gz -C /tmp/limine-src || die "limine tarball unpack failed"
    LDIR="/tmp/limine-src/limine-${LIMINE_VER}"
    [[ -d "$LDIR" ]] || die "limine source dir missing in the tarball (layout changed?)"
    LCONF_ARGS=(--enable-bios --enable-bios-cd --enable-uefi-x86-64 --enable-uefi-cd)
    if [[ "$ARCH" == "aarch64" ]]; then
        LCONF_ARGS=(--enable-uefi-aarch64 --enable-uefi-cd)
    fi
    mkdir -p "${LDIR}/build-x86"   # out-of-tree build directory
    ( cd "${LDIR}/build-x86" && ../configure "${LCONF_ARGS[@]}" && make -j"$(nproc)" ) \
        || die "building Limine from source failed (clang/lld/nasm/mtools needed; see PREFLIGHT)"
    mkdir -p "${LIMINE_BIN}"
    cp -f "${LDIR}/build-x86/bin/limine-bios.sys" \
          "${LDIR}/build-x86/bin/limine-bios-cd.bin" \
          "${LDIR}/build-x86/bin/limine-uefi-cd.bin" \
          "${LIMINE_BIN}/" 2>/dev/null \
        || die "expected Limine binaries missing after the build (layout changed?)"
    cp -f "${LDIR}/build-x86/bin/limine" "${LIMINE_BIN}/limine" \
        || die "the limine host tool was not built (needed for bios-install)"
    for efi in BOOTX64.EFI BOOTAA64.EFI; do
        [[ -f "${LDIR}/build-x86/bin/${efi}" ]] && cp -f "${LDIR}/build-x86/bin/${efi}" "${LIMINE_BIN}/"
    done
else
    echo "(cached Limine build: ${LIMINE_BIN})"
fi
[[ -f "${LIMINE_BIN}/limine-bios.sys" && -f "${LIMINE_BIN}/limine-bios-cd.bin" \
    && -f "${LIMINE_BIN}/limine-uefi-cd.bin" && -x "${LIMINE_BIN}/limine" ]] \
    || die "Limine binaries incomplete in ${LIMINE_BIN} (re-run with --clean)"

install -d "${STAGE}/usr/share/limine"
install -m644 "${LIMINE_BIN}/limine-bios.sys" "${STAGE}/usr/share/limine/"
install -m644 "${LIMINE_BIN}/limine-bios-cd.bin" "${STAGE}/usr/share/limine/"
install -m644 "${LIMINE_BIN}/limine-uefi-cd.bin" "${STAGE}/usr/share/limine/"
if [[ "$ARCH" == "aarch64" ]]; then
    [[ -f "${LIMINE_BIN}/BOOTAA64.EFI" ]] || die "BOOTAA64.EFI missing (aarch64 build)"
    install -m644 "${LIMINE_BIN}/BOOTAA64.EFI" "${STAGE}/EFI/BOOT/BOOTAA64.EFI"
else
    [[ -f "${LIMINE_BIN}/BOOTX64.EFI" ]] || die "BOOTX64.EFI missing (x86_64 build)"
    install -m644 "${LIMINE_BIN}/BOOTX64.EFI" "${STAGE}/EFI/BOOT/BOOTX64.EFI"
fi
# Limine must find limine-bios.sys + limine.conf at the ISO root or /boot
install -m644 "${LIMINE_BIN}/limine-bios.sys" "${STAGE}/boot/limine-bios.sys"

# limine.conf for the live ISO itself (B6: serial + console= everywhere)
# serial FIRST, tty0 LAST: the kernel maps /dev/console to the last
# console=, so systemd's [ OK ] status lands in the QEMU window (tty0)
# while every printk still reaches ttyS0. lingua-session writes the
# READY marker to /dev/ttyS0 explicitly, so boot-test.sh keeps working.
KCONSOLE="console=ttyS0,115200 console=tty0"
# GTK4 entry only makes sense on an ISO built with --gtk (binary + libs).
GTK_MENU=""
if [[ $BUNDLE_GTK -eq 1 ]]; then
    GTK_MENU="
/Lingua Live Installer (GUI, GTK4)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: boot=live ${KCONSOLE} lingua.session=gtk"
fi
cat > "${STAGE}/boot/limine.conf" <<EOF
# Lingua ${VERSION} live ISO boot config
timeout: 5
interface_branding: Lingua Installer
serial: yes
serial_baudrate: 115200

/Lingua Live Installer (GUI)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: boot=live ${KCONSOLE} lingua.session=gui
${GTK_MENU}

/Lingua Live Installer (CLI)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: boot=live ${KCONSOLE} lingua.session=cli

/Lingua Live Installer (GUI, verbose)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: boot=live ${KCONSOLE} lingua.session=gui

/Lingua Live Installer (CLI, verbose — no quiet)
    protocol: linux
    path: boot():/boot/vmlinuz-${VERSION}
    module_path: boot():/boot/initramfs-${VERSION}.img
    cmdline: boot=live ${KCONSOLE} loglevel=7 lingua.session=cli
EOF
# CONFIG.md: config must be at /boot/limine.conf, root, /limine, or /boot/limine
install -m644 "${STAGE}/boot/limine.conf" "${STAGE}/limine.conf"

echo "=== 6/7 packing live userspace (squashfs, xz) ==="
# live-boot looks for /live/filesystem.squashfs on the medium (manpage:
# "Example file structure: /live/filesystem.squashfs"). -no-xattrs kills
# the posix_acl warnings; xz halves the size vs gzip.
#
# The -e list drops the build-time /dev /proc /sys /run /boot CONTENTS,
# but initramfs-tools' init-bottom moves the initramfs's /dev, /run and
# /sys onto ${rootmnt}, and /init moves /proc — if the mountpoint
# DIRECTORIES are not in the image, that fails ("mount: /root/dev:
# mount point does not exist"), run-init cannot open ${rootmnt}/dev/console
# and PID 1 dies with a kernel panic (real boot failure 2026-12-10).
# -p recreates them as empty dirs. mksquashfs's -e is greedy: it consumes
# EVERY argument after it as an exclude pattern, silently swallowing
# -noappend/-comp xz (the old order produced an appending, gzip image).
# So all options go first, -e is last.
mkdir -p "${STAGE}/live"
mksquashfs "$WORK" "${STAGE}/live/filesystem.squashfs" \
    -p 'dev d 0755 0 0' -p 'proc d 0555 0 0' \
    -p 'sys d 0555 0 0' -p 'run d 0755 0 0' \
    -noappend -no-xattrs -comp xz \
    -e proc -e sys -e dev -e run -e boot \
    || die "mksquashfs of the live userspace failed"
[[ -s "${STAGE}/live/filesystem.squashfs" ]] || die "squashfs image is empty"
# Hard guard: the live root MUST carry the virtual-fs mountpoints.
# Capture the listing once: piping unsquashfs into `grep -q` makes grep
# exit on the first match, unsquashfs die of SIGPIPE, and `set -o pipefail`
# then fails the build despite the match.
SQUASH_LIST="$(unsquashfs -l "${STAGE}/live/filesystem.squashfs" 2>/dev/null)" \
    || die "cannot list the squashfs image (unsquashfs failed)"
for mnt in dev proc sys run; do
    grep -qx "squashfs-root/${mnt}" <<<"$SQUASH_LIST" \
        || die "squashfs is missing /${mnt} — initramfs cannot move the virtual filesystems onto the root and PID 1 will panic"
done

echo "=== 7/7 xorriso (hybrid BIOS+UEFI ISO with Limine) ==="
# -J (Joliet) dropped: it only produces warnings for the long Nix store
# paths (B7). Rock Ridge (-R) is what Linux reads anyway.
if [[ "$ARCH" == "aarch64" ]]; then
    # aarch64: UEFI-only ISO (no BIOS world on arm); EFI boot via limine-uefi-cd
    xorriso -as mkisofs -R -r -V "LINGUA" \
        --efi-boot usr/share/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label \
        "$STAGE" -o "$OUT_ISO" \
        || die "xorriso failed to create the aarch64 ISO"
else
    xorriso -as mkisofs -R -r -V "LINGUA" \
        -b usr/share/limine/limine-bios-cd.bin \
        -no-emul-boot -boot-load-size 4 -boot-info-table \
        --efi-boot usr/share/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label \
        "$STAGE" -o "$OUT_ISO" \
        || die "xorriso failed to create the hybrid ISO"

    # BIOS stage 1/2 embedding — required for BIOS boot, not optional.
    # bin/limine is the host tool we BUILT from the source tarball (A5).
    "${LIMINE_BIN}/limine" bios-install "$OUT_ISO" \
        || die "limine bios-install failed (BIOS boot would not work)"
fi

echo
echo "=== DONE ==="
ls -la "$OUT_ISO"
fix_ownership || true
echo
if [[ "$ARCH" == "aarch64" ]]; then
    echo "Boot it:    ./scripts/run-qemu.sh --iso ${OUT_ISO} --arch aarch64 --uefi"
else
    echo "Boot it:    ./scripts/run-qemu.sh --iso ${OUT_ISO}"
    echo "Headless:   ./scripts/boot-test.sh ${OUT_ISO}   (BIOS; add --uefi for OVMF)"
fi
echo "USB write:  dd if=${OUT_ISO} of=/dev/sdX bs=4M conv=fsync"
