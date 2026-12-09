#!/usr/bin/env bash
# build-kernel.sh — download and build the Linux kernel for the Lingua ISO.
#
# Builds the latest stable kernel (7.3.8 at the time of writing) with a
# config tuned for a live installer ISO:
#   - every disk/fs/net driver built-in where feasible (no initramfs dance)
#   - virtio/QEMU first-class (the installer is VM-only in phase 1)
#   - NVIDIA/Nouveau + common WiFi drivers as modules for the live env
#
# Usage: ./scripts/build-kernel.sh [--version 7.3.8] [--jobs N] [--out DIR]
set -euo pipefail

VERSION="7.3.8"
JOBS="$(nproc 2>/dev/null || echo 4)"
OUT_DIR="$(pwd)/build"
KERNEL_TAR=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --version) VERSION="$2"; shift 2 ;;
        --jobs)    JOBS="$2"; shift 2 ;;
        --out)     OUT_DIR="$2"; shift 2 ;;
        -h|--help) echo "usage: $0 [--version X.Y.Z] [--jobs N] [--out DIR]"; exit 0 ;;
        *) echo "unknown arg: $1" >&2; exit 1 ;;
    esac
done

echo "=== Lingua kernel build: linux-${VERSION} ==="

# ---------------------------------------------------------------- preflight
# Check every host tool + header the kernel build needs, BEFORE downloading
# or building anything (a missing flex/bison/libelf only explodes 20 minutes
# into `make`, with an error nobody can read). Header checks are a real
# compile probe, not just file lookups.
preflight() {
    local missing=0
    local tool
    local -a tools=(curl xz tar flex bison bc gcc make perl python3 cpio kmod rsync)
    for tool in "${tools[@]}"; do
        if ! command -v "$tool" >/dev/null 2>&1; then
            echo "PREFLIGHT: missing host tool: ${tool}" >&2
            missing=1
        fi
    done

    # header probes: the kernel needs libssl (MODULE_SIG / extract-cert)
    # and libelf (CONFIG_STACK_VALIDATION / objtool). Compile, don't guess.
    local CC
    CC="$(command -v gcc || command -v cc || true)"
    if [[ -n "$CC" ]]; then
        if ! echo '#include <openssl/ssl.h>'  | "$CC" -fsyntax-only -x c - >/dev/null 2>&1; then
            echo "PREFLIGHT: libssl headers not usable (need openssl development headers)" >&2
            missing=1
        fi
        if ! echo '#include <libelf.h>'       | "$CC" -fsyntax-only -x c - >/dev/null 2>&1 \
           && ! echo '#include <gelf.h>'      | "$CC" -fsyntax-only -x c - >/dev/null 2>&1; then
            echo "PREFLIGHT: libelf headers not usable (need elfutils/libelf development headers)" >&2
            missing=1
        fi
    fi

    if [[ $missing -eq 1 ]]; then
        echo "PREFLIGHT: install the missing tools/headers for your distro:" >&2
        local os_family=""
        if [[ -r /etc/os-release ]]; then
            # shellcheck disable=SC1091
            . /etc/os-release 2>/dev/null || true
        fi
        case "${ID:-} ${ID_LIKE:-}" in
            *arch*)   os_family="arch" ;;
            *fedora*|*rhel*|*centos*) os_family="fedora" ;;
            *void*)   os_family="void" ;;
            *debian*|*ubuntu*) os_family="debian" ;;
        esac
        case "$os_family" in
            arch)    echo "  pacman -S flex bison bc gcc make perl python cpio kmod rsync libelf openssl xz curl" >&2 ;;
            fedora)  echo "  dnf install flex bison bc gcc make perl python3 cpio kmod rsync openssl-devel elfutils-libelf-devel xz curl" >&2 ;;
            void)    echo "  xbps-install flex bison bc gcc make perl python3 cpio kmod rsync libelf-devel openssl-devel xz curl" >&2 ;;
            debian)  echo "  apt install flex bison bc gcc make perl python3 cpio kmod rsync libssl-dev libelf-dev xz-utils curl" >&2 ;;
        esac
        if [[ -z "$os_family" ]]; then
            echo "  Debian/Ubuntu: apt install flex bison bc gcc make perl python3 cpio kmod rsync libssl-dev libelf-dev xz-utils curl" >&2
        fi
        echo "  Arch:    pacman -S flex bison bc gcc make perl python cpio kmod rsync libelf openssl xz curl" >&2
        echo "  Fedora:  dnf install flex bison bc gcc make perl python3 cpio kmod rsync openssl-devel elfutils-libelf-devel xz curl" >&2
        echo "  Void:    xbps-install flex bison bc gcc make perl python3 cpio kmod rsync libelf-devel openssl-devel xz curl" >&2
        return 1
    fi
    echo "PREFLIGHT: host tools + libssl/libelf headers OK"
    return 0
}

preflight || exit 1

mkdir -p "${OUT_DIR}"
cd "${OUT_DIR}"

TARBALL="linux-${VERSION}.tar.xz"
URL="https://cdn.kernel.org/pub/linux/kernel/v${VERSION%%.*}.x/${TARBALL}"

if [[ ! -f "${TARBALL}" ]]; then
    echo "downloading ${URL}"
    curl -fL --retry 3 -o "${TARBALL}" "${URL}"
fi

if [[ ! -d "linux-${VERSION}" ]]; then
    tar -xf "${TARBALL}"
fi

cd "linux-${VERSION}"

# ---------------------------------------------------------------- config
# Start from a defconfig and flip the installer-critical options.
[[ -f .config ]] || make defconfig

# Helper to set options whether they're =y, =m or unset
setopt() { # setopt ANSWER OPTION
    sed -i -E "s/^# CONFIG_${2} is not set/CONFIG_${2}=${1}/; s/^CONFIG_${2}=.*/CONFIG_${2}=${1}/" .config
    grep -q "CONFIG_${2}=${1}" .config || echo "CONFIG_${2}=${1}" >> .config
}

# --- virtualization (installer is VM-only in phase 1; keep it lean and fast)
for opt in VIRTIO VIRTIO_PCI VIRTIO_BLK VIRTIO_NET VIRTIO_CONSOLE VIRTIO_PCI_LEGACY; do
    setopt y "$opt"
done
for opt in KVM_GUEST PARAVIRT PARAVIRT_SPINLOCKS HYPERV VMWARE_BALLOON XEN; do
    setopt y "$opt"
done

# --- filesystems for every supported distro
for opt in EXT4_FS BTRFS_FS XFS_FS F2FS_FS VFAT_FS NLS_CODEPAGE_437 NLS_ISO8859_1; do
    setopt y "$opt"
done
for opt in ISO9660_FS UDF_FS SQUASHFS OVERLAYFS; do
    setopt y "$opt"
done

# --- partitioning + storage
for opt in PARTITION_ADVANCED MSDOS_PARTITION EFI_PARTITION BLK_DEV_SD BLK_DEV_SR \
           BLK_DEV_NVME MD; do
    setopt y "$opt"
done

# --- networking: ethernet + wifi (WiFi login is a first-class installer step)
for opt in NET E1000 E1000E IGB I40E R8169 ATL1C ATL2 ATL1E 8139CP 8139TOO \
           WLAN MAC80211 CFG80211; do
    setopt y "$opt"
done
# common WiFi chipsets as modules (live env loads them when present)
for opt in ATH9K ATH10K ATH10K_PCI ATH11K ATH12K IWLWIFI IWLMVM RT2X00 RT2800USB \
           RTL8XXXU MT7921E CARL9170 BRCMSMAC; do
    setopt m "$opt"
done

# --- NVIDIA hardware support in the live env
setopt y DRM
setopt m DRM_NOUVEAU
for opt in DRM_VIRTIO_GPU DRM_QXL VMWGFX; do
    setopt y "$opt"
done

# --- boot + firmware support
for opt in DEVTMPFS DEVTMPFS_MOUNT TMPFS PROC_FS SYSFS FUSE_FS; do
    setopt y "$opt"
done
setopt y FW_LOADER
# NVRAM copy + legacy MBR booting
for opt in MISC_FILESYSTEMS; do
    setopt y "$opt"
done
setopt y EFI_STUB           # EFISTUB bootloader option needs this

# USB (installer media + keyboards)
for opt in USB USB_SUPPORT USB_XHCI_HCD USB_EHCI_HCD USB_UHCI_HCD USB_STORAGE \
           USB_HID HID_GENERIC HIDRAW; do
    setopt y "$opt"
done

# --- crypto for LUKS plumbing
for opt in BLK_DEV_DM CRYPTO_SHA256 CRYPTO_SHA512 CRYPTO_AES; do
    setopt y "$opt"
done

# keep the build sane for a live ISO
setopt y IKCONFIG
setopt y IKCONFIG_PROC
setopt y PRINTK
setopt y TTY
setopt y SERIAL_8250
setopt y SERIAL_8250_CONSOLE

make olddefconfig
echo
echo "=== building with ${JOBS} jobs (this takes a while) ==="
make -j"${JOBS}"

echo
echo "=== kernel artifacts ==="
ls -la arch/x86/boot/bzImage vmlinux 2>/dev/null || true
echo
echo "Kernel: ${OUT_DIR}/linux-${VERSION}/arch/x86/boot/bzImage"
echo "Modules install to: ${OUT_DIR}/linux-${VERSION}/ (make modules_install)"
echo "Done."
