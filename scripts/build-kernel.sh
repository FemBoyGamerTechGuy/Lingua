#!/usr/bin/env bash
# build-kernel.sh — download and build the Linux kernel for the Lingua ISO.
#
# Builds the latest stable kernel (7.3.8 at the time of writing) with a
# config tuned for a live installer ISO:
#   - every disk/fs/net driver built-in where feasible (the live ISO
#     still ships an initramfs — live-boot needs one to find and mount
#     the squashfs — but the config avoids module-hunting in it)
#   - virtio/QEMU first-class (the installer is VM-only in phase 1)
#   - NVIDIA/Nouveau + common WiFi drivers as modules for the live env
#
# Usage: ./scripts/build-kernel.sh [--version 7.3.8] [--jobs N] [--out DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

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
for opt in ISO9660_FS UDF_FS SQUASHFS OVERLAY_FS; do
    setopt y "$opt"
done
# squashfs decompressors (live-boot's rootfs is xz-compressed)
for opt in SQUASHFS_ZLIB SQUASHFS_XZ SQUASHFS_LZ4 BLK_DEV_LOOP; do
    setopt y "$opt"
done
# the ATA/SATA drivers QEMU's default IDE/AHCI disks and real hardware use
for opt in ATA ATA_PIIX ATA_GENERIC SATA_AHCI PATA_ACPI; do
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

# --- framebuffer console: boot/systemd/CLI text must be visible on the
# local display (tty0), not only on the serial console. QEMU's default
# stdvga needs bochs-drm; UEFI GOP / legacy VBE need the system-framebuffer
# DRM drivers. Without FB + DRM_FBDEV_EMULATION the window stays frozen on
# the firmware's last frame while everything prints to ttyS0.
for opt in FB FRAMEBUFFER_CONSOLE VT_HW_CONSOLE_BINDING SYSFB; do
    setopt y "$opt"
done
setopt y DRM_FBDEV_EMULATION
for opt in DRM_EFIDRM DRM_VESADRM DRM_SIMPLEDRM DRM_BOCHS; do
    setopt y "$opt"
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

# ---------------------------------------------------------------- verify
# setopt silently ignores unknown symbols (sed just doesn't match), and
# olddefconfig can drop options whose dependencies vanished. VERIFY every
# option the live ISO genuinely needs — a missing SQUASHFS or OVERLAY_FS
# means an unbootable ISO that fails 20 minutes later in ways nobody can
# read. Fail HERE, with the symbol name.
# scripts/kernel-config-check.sh does the checking (also usable standalone
# against an extracted /proc/config.gz or any .config).
CHECKER="${OUT_DIR}/linux-${VERSION}/../kernel-config-check.sh"
[[ -f "$CHECKER" ]] || CHECKER="${SCRIPT_DIR}/kernel-config-check.sh"
if [[ -f "$CHECKER" ]]; then
    bash "$CHECKER" .config || exit 1
else
    echo "WARNING: kernel-config-check.sh not found; skipping config verification" >&2
fi

echo
echo "=== building with ${JOBS} jobs (this takes a while) ==="
# KALLSYMS_EXTRA_PASS: the final vmlinux link occasionally dies with
# "Inconsistent kallsyms data" (symbol offsets shift between passes);
# the kernel's own Makefile suggests this exact workaround.
#
# Retries: Debian trixie's binutils 2.44 ld is FLAKY on this kernel's
# final link — it segfaults in libbfd or reports bogus "relocation
# truncated to fit" errors nondeterministically (same inputs, same
# command: one run crashes, the next produces a good vmlinux). The
# compile itself is done by then; re-running make only redoes the links.
# Retry the make instead of failing a 20-minute build on a linker bug.
make_kernel() {
    make -j"${JOBS}" KALLSYMS_EXTRA_PASS=1
}
attempt=1
while ! make_kernel; do
    if (( attempt >= 4 )); then
        die "kernel build failed 4 times — if the last error is a segfault or bogus relocation error in ld, it is the binutils 2.44 bug (try installing a newer binutils or building on another distro)"
    fi
    echo
    echo "!!! make failed (attempt ${attempt}/4) — retrying."
    echo "    If the error was a segfault/assertion/truncated relocation in ld,"
    echo "    that is the known flaky binutils 2.44 link; the retry usually succeeds."
    attempt=$((attempt + 1))
    sleep 2
done

echo
echo "=== kernel artifacts ==="
if [[ "$(uname -m)" == "aarch64" ]]; then
    ls -la arch/arm64/boot/Image vmlinux 2>/dev/null || true
else
    ls -la arch/x86/boot/bzImage vmlinux 2>/dev/null || true
fi

# ---------------------------------------------------------------- modules
# build-iso.sh bind-mounts <kernel-dir>/modules onto the live chroot's
# /lib/modules/<version>/ and runs mkinitramfs inside — so modules/ must
# contain the CONTENTS of a lib/modules/<version>/ directory directly:
# modules.dep, modules.alias, kernel/... (NOT a nested <version>/ dir).
echo
echo "=== installing modules to ${OUT_DIR}/linux-${VERSION}/modules ==="
MOD_TMP="$(mktemp -d "${OUT_DIR}/mod-install.XXXXXX")"
# depmod lives in /sbin or /usr/sbin (kmod package) — make sure it is found
PATH="/sbin:/usr/sbin:${PATH}" \
    make modules_install \
        INSTALL_MOD_PATH="${MOD_TMP}" \
        INSTALL_MOD_STRIP=1 \
    || { rm -rf "$MOD_TMP"; die "modules_install failed"; }
MOD_ROOT="${MOD_TMP}/lib/modules/${VERSION}"
[[ -d "$MOD_ROOT" ]] || { rm -rf "$MOD_TMP"; die "modules_install produced no lib/modules/${VERSION}"; }
# replace the destination with the fresh tree
rm -rf "${OUT_DIR}/linux-${VERSION}/modules"
mkdir -p "${OUT_DIR}/linux-${VERSION}"
mv "$MOD_ROOT" "${OUT_DIR}/linux-${VERSION}/modules"
rm -rf "$MOD_TMP"
# build/source symlinks point into the build tree (build/) and source dir —
# they are useless on the ISO (no compiler/toolchain there) and they break
# mksquashfs/chroot copies. Drop them.
rm -f "${OUT_DIR}/linux-${VERSION}/modules/build" \
      "${OUT_DIR}/linux-${VERSION}/modules/source"
# the files mkinitramfs/depmod need must exist directly under modules/
[[ -f "${OUT_DIR}/linux-${VERSION}/modules/modules.dep" ]] \
    || die "modules.dep missing after modules_install — depmod did not run (kmod installed?)"

echo
echo "Kernel image: ${OUT_DIR}/linux-${VERSION}/arch/x86/boot/bzImage (aarch64: arch/arm64/boot/Image)"
echo "Modules:      ${OUT_DIR}/linux-${VERSION}/modules/  (modules.dep, kernel/... — this is what build-iso.sh mounts)"
echo "Done."
