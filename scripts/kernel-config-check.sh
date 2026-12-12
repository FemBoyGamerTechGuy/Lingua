#!/usr/bin/env bash
# kernel-config-check.sh — verify a kernel .config has every option the
# Lingua live ISO needs. Part of Lingua. GPL-3.0-or-later.
#
# setopt in build-kernel.sh silently ignores unknown symbols, and
# `make olddefconfig` drops options whose dependencies vanished — so the
# ONLY reliable way to know the config is right is to check the final
# .config. Used by build-kernel.sh right after olddefconfig; also works
# standalone against any .config (e.g. zcat /proc/config.gz | tmp).
#
# Usage: kernel-config-check.sh [.config]   (default: ./".config" in cwd)
set -u

CONFIG="${1:-.config}"
[[ -f "$CONFIG" ]] || { echo "kernel-config-check: no .config at ${CONFIG}" >&2; exit 2; }

# required for the live ISO to boot at all
REQUIRED_Y=(
    # live medium + squashfs root + overlay (live-boot's writable layer)
    ISO9660_FS SQUASHFS SQUASHFS_ZLIB SQUASHFS_XZ OVERLAY_FS
    # the loop device live-boot mounts the squashfs through
    BLK_DEV_LOOP
    # storage: QEMU IDE/AHCI/virtio + real disks
    BLK_DEV_SD BLK_DEV_SR ATA ATA_PIIX SATA_AHCI VIRTIO_BLK
    # partitions
    EFI_PARTITION MSDOS_PARTITION
    # the live environment's device manager + tmpfs (/run)
    DEVTMPFS DEVTMPFS_MOUNT TMPFS
    # filesystems the installer writes
    EXT4_FS VFAT_FS
    # cmdline/serial console (boot-test.sh reads the serial line)
    PROC_FS SYSFS PRINTK TTY SERIAL_8250 SERIAL_8250_CONSOLE
    # local display: framebuffer console for boot messages + the CLI on
    # tty1, and DRM drivers for QEMU stdvga and firmware framebuffers.
    # Without these the QEMU window stays on Limine's last frame.
    FB FRAMEBUFFER_CONSOLE VT_HW_CONSOLE_BINDING DRM_FBDEV_EMULATION
    DRM_BOCHS DRM_VIRTIO_GPU DRM_EFIDRM DRM_VESADRM
)

# may be =y or =m (module is fine — initramfs/mkinitramfs loads it)
REQUIRED_ANY=(
    VIRTIO_NET            # QEMU NAT networking
    NET
)

# required ABSENT or =n is NOT checked here — only what must exist.

fail=0
for sym in "${REQUIRED_Y[@]}"; do
    if ! grep -qE "^CONFIG_${sym}=y" "$CONFIG"; then
        got="$(grep -E "^CONFIG_${sym}=" "$CONFIG" | head -1)"
        echo "KERNEL-CONFIG FAIL: CONFIG_${sym}=y is REQUIRED for the live ISO," >&2
        echo "                   but the config has: ${got:-<symbol missing entirely>}" >&2
        fail=1
    fi
done
for sym in "${REQUIRED_ANY[@]}"; do
    if ! grep -qE "^CONFIG_${sym}=[ym]" "$CONFIG"; then
        echo "KERNEL-CONFIG FAIL: CONFIG_${sym}=y or =m is REQUIRED (=m allowed), not set" >&2
        fail=1
    fi
done

if [[ $fail -eq 1 ]]; then
    echo >&2
    echo "kernel-config-check: the config is missing required options." >&2
    echo "  If symbols are 'missing entirely': a dependency is off — check the" >&2
    echo "  depends-on chain in the Kconfig, or the symbol name spelling." >&2
    echo "  If you edited build-kernel.sh's setopt lists: symbols that setopt" >&2
    echo "  appends but olddefconfig rejects do NOT appear in .config at all." >&2
    exit 1
fi

n_y=$(grep -cE '^CONFIG_.*=y' "$CONFIG")
n_m=$(grep -cE '^CONFIG_.*=m' "$CONFIG")
echo "kernel-config-check: OK — all required options present (${n_y} built-in, ${n_m} modules)"
exit 0
