#!/usr/bin/env bash
# make-vdisk.sh — create the test virtual disks used by run-qemu.sh.
#
# Lingua phase 1 must ONLY ever run against virtual disks. This script
# creates clean, disposable qcow2 targets with an (optional) OS already
# on them, so you can verify the installer wipes/reinstalls correctly.
#
# Usage: ./scripts/make-vdisk.sh [--name testdisk] [--size 40G] [--gpt] [--fresh]
set -euo pipefail

NAME="testdisk"
SIZE="40G"
GPT=""
FRESH=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --name) NAME="$2"; shift 2 ;;
        --size) SIZE="$2"; shift 2 ;;
        --gpt)  GPT="1"; shift ;;
        --fresh) FRESH="1"; shift ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "unknown arg: $1" >&2; exit 1 ;;
    esac
done

DISK="${NAME}.qcow2"
if [[ -f "$DISK" && -z "$FRESH" ]]; then
    echo "${DISK} already exists (use --fresh to recreate)" >&2
    exit 0
fi

command -v qemu-img >/dev/null || { echo "qemu-img missing (apt install qemu-utils)" >&2; exit 1; }

rm -f "$DISK"
qemu-img create -f qcow2 "$DISK" "$SIZE"
echo "created ${DISK} (${SIZE}, qcow2)"

if [[ -n "$GPT" ]]; then
    # pre-partition via a quick guestfish-style sfdisk in place?  Keep it
    # simple: raw sfdisk on a loop of the qcow2 is not possible; users who
    # want a pre-partitioned disk can convert: qemu-img convert to raw,
    # sfdisk, convert back.  Phase 1: fresh disks are the default.
    echo "note: --gpt pre-partitioning is not needed; guided mode partitions it"
fi

cat <<EOF

Next:
  ./scripts/run-qemu.sh --iso lingua-7.3.8.iso --disk ${DISK}
EOF
