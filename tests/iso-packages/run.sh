#!/usr/bin/env bash
# iso-packages-test.sh — static checks on build-iso.sh's live-root package list.
#
# Regression for the 2026-12-10 boot panic:
#   * debootstrap's --include ASSIGNS ADDITIONAL (it does not append), so six
#     separate --include= flags installed only the last six packages;
#   * live-boot never entered the live root, /init could not source
#     /scripts/live, PID 1 exited with status 2 -> kernel panic;
#   * the same list also named packages that do not exist in trixie
#     (wpa_supplicant, blkid, sfdisk), which the overwrite bug had hidden.
set -u

SCRIPT="$(cd "$(dirname "$0")/../.." && pwd)/scripts/build-iso.sh"
PASS=0; FAIL=0
ok()  { PASS=$((PASS+1)); echo "  ok: $1"; }
bad() { FAIL=$((FAIL+1)); echo "  FAIL: $1"; }

# The LIVE_PACKAGES=( ... ) block, and the debootstrap invocation itself.
PKGS="$(sed -n '/^LIVE_PACKAGES=(/,/^)/p' "$SCRIPT")"
DEB="$(sed -n '/debootstrap --variant=minbase/,/trixie "\$WORK"/p' "$SCRIPT")"
[[ -n "$PKGS" ]] && ok "LIVE_PACKAGES array found" || bad "LIVE_PACKAGES array missing"
[[ -n "$DEB"  ]] && ok "debootstrap invocation found" || bad "debootstrap invocation missing"

echo
echo "== T1: exactly ONE --include= (debootstrap overwrites, never appends) =="
n=$(grep -c -- '--include=' <<<"$DEB")
[[ "$n" -eq 1 ]] && ok "one --include flag (found ${n})" \
    || bad "expected 1 --include flag, found ${n} — only the last list would install"
grep -q -- '--include="\$LIVE_PACKAGES_CSV"' <<<"$DEB" \
    && ok "the include list is generated from LIVE_PACKAGES" \
    || bad "debootstrap does not use \$LIVE_PACKAGES_CSV"

echo
echo "== T2: packages the live boot depends on are present =="
for p in live-boot live-boot-initramfs-tools systemd udev initramfs-tools \
         squashfs-tools xserver-xorg debootstrap arch-install-scripts \
         e2fsprogs dosfstools btrfs-progs; do
    grep -qw -- "$p" <<<"$PKGS" && ok "lists ${p}" || bad "missing ${p}"
done

echo
echo "== T3: package names that do not exist in trixie are gone =="
for p in wpa_supplicant blkid sfdisk; do
    grep -qw -- "$p" <<<"$PKGS" && bad "invalid package name: ${p}" \
        || ok "no invalid package ${p}"
done
grep -qw -- 'wpasupplicant' <<<"$PKGS" && ok "uses Debian's wpasupplicant" \
    || bad "wpasupplicant missing"

echo
echo "== T4: build-time guards against the panic =="
grep -q "grep -qx 'scripts/live'" "$SCRIPT" \
    && ok "initramfs is checked for /scripts/live" \
    || bad "no initramfs /scripts/live guard"
grep -q "ensure_live_packages$" "$SCRIPT" \
    && ok "kept live roots are checked/healed" \
    || bad "ensure_live_packages is never called"
grep -q '^ensure_live_packages()' "$SCRIPT" \
    && ok "ensure_live_packages is defined" \
    || bad "ensure_live_packages missing"

echo
echo "==============================="
echo "PASS=$PASS FAIL=$FAIL"
exit $((FAIL>0 ? 1 : 0))
