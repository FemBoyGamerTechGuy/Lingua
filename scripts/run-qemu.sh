#!/usr/bin/env bash
# run-qemu.sh — boot the Lingua ISO in QEMU, BIOS or UEFI, with a test disk.
# --arch aarch64 boots the arm64 ISO under qemu-system-aarch64 (virt
# machine, AAVMF firmware, UEFI-only).
#
# SAFE BY DEFAULT:
#   - runs the ISO + virtual disks only (Lingua phase 1 is VM-only)
#   - user networking with NAT (the installer needs internet)
#   - -snapshot semantics optional; without --persist the test disk is not
#     modified... no: the whole point is installing to it. Default: the
#     disk IS written (that's the test). Use --snapshot for throwaway runs.
#
# Usage:
#   ./scripts/run-qemu.sh --iso lingua-7.3.8.iso [--disk testdisk.qcow2]
#                         [--uefi] [--mem 4096] [--cores 4] [--snapshot]
#                         [--serial] [--kvm]
set -euo pipefail

ISO=""
DISK=""
UEFI=""
ARCH="x86_64"
MEM="4096"
CORES="4"
SNAPSHOT=""
SERIAL=""
KVM=""
QDISPLAY="-display gtk,show-cursor=on"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --iso)     ISO="$2"; shift 2 ;;
        --disk)    DISK="$2"; shift 2 ;;
        --uefi)    UEFI="1"; shift ;;
        --arch)    ARCH="$2"; shift 2 ;;
        --mem)     MEM="$2"; shift 2 ;;
        --cores)   CORES="$2"; shift 2 ;;
        --snapshot) SNAPSHOT="-snapshot"; shift ;;
        --serial)  SERIAL="1"; QDISPLAY="-nographic"; shift ;;
        --kvm)     KVM="1"; shift ;;
        -h|--help) sed -n '2,18p' "$0"; exit 0 ;;
        *) echo "unknown arg: $1" >&2; exit 1 ;;
    esac
done

[[ -n "$ISO" ]] || { echo "usage: $0 --iso <lingua.iso> [--disk d.qcow2] [--uefi] ..." >&2; exit 1; }
[[ -f "$ISO" ]] || { echo "ISO not found: $ISO" >&2; exit 1; }

# accel: prefer KVM, fall back to TCG (works everywhere, slower)
ACCEL="-accel tcg"
if [[ -n "$KVM" ]] || [[ -w /dev/kvm ]]; then
    ACCEL="-enable-kvm -cpu host" 2>/dev/null || ACCEL="-accel tcg"
    [[ -w /dev/kvm ]] || ACCEL="-accel tcg"
fi

DISK_ARGS=()
if [[ -n "$DISK" ]]; then
    [[ -f "$DISK" ]] || { echo "disk not found: $DISK (create with make-vdisk.sh)" >&2; exit 1; }
    DISK_ARGS=(-drive file="$DISK",format=qcow2,if=virtio)
fi

QEMU="qemu-system-x86_64"
EXTRA=""
POINTER=()
if [[ "$ARCH" == "x86_64" ]]; then
    # absolute pointer: the guest cursor follows the host cursor and QEMU
    # never grabs/hides it, which also keeps the pointer visible in the
    # GTK/SDL window. The default PS/2 mouse needs a grab and can end up
    # invisible in some display backends. QEMU 10's pc machine has USB off
    # by default, so enable the controller explicitly.
    POINTER=(-usb -device usb-tablet)
fi
if [[ "$ARCH" == "aarch64" ]]; then
    QEMU="qemu-system-aarch64"
    MACHINE="-machine virt -cpu cortex-a72"
    # aarch64 is UEFI-only: need AAVMF/arm UEFI firmware
    FWS=(/usr/share/AAVMF/AAVMF_CODE.fd /usr/share/qemu-efi-aarch64/QEMU_EFI.fd          /usr/share/ovmf/AABASE_4M.fd /usr/share/OVMF/QEMU_EFI.fd)
    FW=""
    for f in "${FWS[@]}"; do [[ -f "$f" ]] && FW="$f" && break; done
    [[ -n "$FW" ]] || { echo "aarch64 UEFI firmware not found; install aaovmf/AAVMF (apt install ovmf provides QEMU_EFI)" >&2; exit 1; }
    BIOS_ARGS=(-drive if=pflash,format=raw,readonly=on,file="$FW" -machine virt -cpu cortex-a72)
    echo "boot: aarch64 UEFI ($FW)"
elif [[ -n "$UEFI" ]]; then
    # OVMF firmware: /usr/share/OVMF or /usr/share/ovmf depending on distro
    FWS=(/usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/ovmf/OVMF.fd /usr/share/ovmf/OVMF_CODE_4M.fd)
    FW=""
    for f in "${FWS[@]}"; do [[ -f "$f" ]] && FW="$f" && break; done
    [[ -n "$FW" ]] || { echo "UEFI firmware not found; install ovmf (apt install ovmf)" >&2; exit 1; }
    BIOS_ARGS=(-drive if=pflash,format=raw,readonly=on,file="$FW")
    echo "boot: UEFI ($FW)"
else
    # SeaBIOS (QEMU default) = BIOS/MBR boot path
    BIOS_ARGS=()
    echo "boot: BIOS (SeaBIOS)"
fi

NET=(-netdev user,id=n0,hostfwd=tcp::60022-:22 -device virtio-net-pci,netdev=n0)

echo "starting QEMU (${ARCH}): iso=$ISO disk=${DISK:-none} mem=${MEM}M cores=$CORES"
exec "$QEMU" \
    $ACCEL \
    -m "$MEM" -smp "$CORES" \
    -cdrom "$ISO" \
    "${DISK_ARGS[@]}" \
    "${BIOS_ARGS[@]}" \
    "${NET[@]}" \
    "${POINTER[@]}" \
    $SNAPSHOT \
    -serial mon:stdio \
    $QDISPLAY \
    $EXTRA
