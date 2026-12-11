#!/usr/bin/env bash
# boot-test.sh — headless boot verification for the Lingua live ISO.
#
# Boots the ISO in QEMU with NO display, captures the serial console
# (the kernel cmdline in limine.conf has console=ttyS0,115200 on every
# entry), and waits for "LINGUA-LIVE-READY" — printed by
# /usr/lib/lingua/lingua-session right before the GUI/CLI session starts.
# Exits 0 only if that line arrived within the timeout.
#
# BIOS first (SeaBIOS, the default). --uefi additionally boots via OVMF
# (both paths matter: limine-bios-cd.bin vs limine-uefi-cd.bin/BOOTX64.EFI).
#
# I (the agent) cannot run this in the sandbox (no root/KVM/OVMF
# guaranteed); it is written for the user's Debian host:
#   ./scripts/boot-test.sh lingua-7.3.8.iso [--timeout 300] [--uefi] [--mem 4096]
set -euo pipefail

ISO=""
TIMEOUT=300
UEFI=0
MEM=4096
READY_LINE="LINGUA-LIVE-READY"

usage() { sed -n '2,16p' "$0"; exit "${1:-0}"; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --timeout) TIMEOUT="$2"; shift 2 ;;
        --uefi)    UEFI=1; shift ;;
        --mem)     MEM="$2"; shift 2 ;;
        -h|--help) usage 0 ;;
        -*)        echo "unknown arg: $1" >&2; usage 1 ;;
        *)         ISO="$1"; shift ;;
    esac
done
[[ -n "$ISO" && -f "$ISO" ]] || { echo "usage: $0 <lingua.iso> [--timeout N] [--uefi] [--mem MB]" >&2; exit 1; }

command -v qemu-system-x86_64 >/dev/null 2>&1 \
    || { echo "boot-test.sh: qemu-system-x86_64 not installed (apt install qemu-system-x86)" >&2; exit 2; }

ACCEL=(-accel tcg)
[[ -w /dev/kvm ]] && ACCEL=(-enable-kvm -cpu host)

BOOTLOG="$(mktemp /tmp/lingua-boot.XXXXXX.log)"
QEMU_PID=""

cleanup() {
    [[ -n "$QEMU_PID" ]] && kill "$QEMU_PID" 2>/dev/null || true
    wait "$QEMU_PID" 2>/dev/null || true
}
trap cleanup EXIT

run_boot() {   # run_boot NAME FW_ARGS...
    local name="$1"; shift
    echo "== boot-test: ${name} (timeout ${TIMEOUT}s, waiting for '${READY_LINE}') =="
    : > "$BOOTLOG"
    qemu-system-x86_64 "${ACCEL[@]}" \
        -m "$MEM" -smp 2 \
        -cdrom "$ISO" \
        "$@" \
        -display none -vga none \
        -serial file:"$BOOTLOG" \
        -no-reboot &
    QEMU_PID=$!

    local waited=0 printed=0
    while kill -0 "$QEMU_PID" 2>/dev/null; do
        if grep -q "$READY_LINE" "$BOOTLOG" 2>/dev/null; then
            echo "boot-test: ${name}: READY after ${waited}s"
            return 0
        fi
        # progress dots so the user sees it is alive
        waited=$((waited + 1))
        if (( waited % 10 == 0 )); then printed=$((printed + 1)); echo "  ... ${waited}s ($(wc -l < "$BOOTLOG" 2>/dev/null || echo 0) console lines so far)"; fi
        if (( waited >= TIMEOUT )); then
            echo "boot-test: ${name}: TIMEOUT after ${waited}s — last console lines:" >&2
            tail -30 "$BOOTLOG" >&2 || true
            return 1
        fi
        sleep 1
    done
    # QEMU exited on its own: either it never booted or it panicked
    if grep -q "$READY_LINE" "$BOOTLOG" 2>/dev/null; then
        echo "boot-test: ${name}: READY (qemu already exited)"
        return 0
    fi
    echo "boot-test: ${name}: QEMU exited early — last console lines:" >&2
    tail -30 "$BOOTLOG" >&2 || true
    return 1
}

fails=0

# --- 1. BIOS (SeaBIOS) ---
if run_boot "BIOS"; then :; else fails=1; fi
[[ -n "$QEMU_PID" ]] && { kill "$QEMU_PID" 2>/dev/null || true; wait "$QEMU_PID" 2>/dev/null || true; QEMU_PID=""; }

# --- 2. UEFI (OVMF), only with --uefi: the UEFI path uses limine-uefi-cd.bin ---
if [[ $UEFI -eq 1 ]]; then
    FW=""
    for f in /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/ovmf/OVMF_CODE_4M.fd \
             /usr/share/ovmf/OVMF.fd /usr/share/qemu/OVMF_CODE.fd; do
        [[ -f "$f" ]] && FW="$f" && break
    done
    if [[ -z "$FW" ]]; then
        echo "boot-test: --uefi requested but no OVMF firmware found (apt install ovmf)" >&2
        fails=1
    else
        if run_boot "UEFI (${FW})" -drive "if=pflash,format=raw,readonly=on,file=${FW}"; then :; else fails=1; fi
        [[ -n "$QEMU_PID" ]] && { kill "$QEMU_PID" 2>/dev/null || true; wait "$QEMU_PID" 2>/dev/null || true; QEMU_PID=""; }
    fi
fi

cp "$BOOTLOG" "${ISO%.iso}-boot-test.log"
echo
if [[ $fails -eq 0 ]]; then
    echo "boot-test: PASS — live session reached '${READY_LINE}' on every requested boot path"
    echo "           full serial console: ${ISO%.iso}-boot-test.log"
    exit 0
fi
echo "boot-test: FAIL — see the console excerpts above and ${ISO%.iso}-boot-test.log" >&2
exit 1
