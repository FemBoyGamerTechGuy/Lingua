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
grep -q -- '--fix-broken install' "$SCRIPT" \
    && ok "kept roots are repaired before installing (dpkg half-configured)" \
    || bad "no --fix-broken repair: a failed debootstrap cannot self-heal"

echo
echo "== T5: live-session paths match live-boot (Debian 13) =="
# live-boot 1:20250815 mounts its overlay at /run/live/overlay; older
# releases used /run/overlay.
# "|" is a TRIGGER prefix (ORed among trigger conditions), not "OR with
# the previous line": prefixing only one path made systemd AND them, so
# the marker unit was skipped and /run/lingua-live{,-device} never
# existed (the installer then cannot detect the live medium). Both paths
# must carry the prefix.
grep -q 'ConditionPathExists=|/run/live/overlay' "$SCRIPT" \
    && ok "marker unit trigger accepts /run/live/overlay" \
    || bad "marker unit does not accept live-boot's /run/live/overlay"
grep -q 'ConditionPathExists=|/run/overlay' "$SCRIPT" \
    && ok "marker unit trigger accepts legacy /run/overlay" \
    || bad "legacy overlay path is not a trigger condition (unit would be ANDed and skipped)"
MARKER="$(cd "$(dirname "$0")/../.." && pwd)/scripts/iso/lingua-live-marker"
grep -q '/run/live/overlay' "$MARKER" \
    && ok "marker script looks at /run/live/overlay" \
    || bad "marker script still only knows /run/overlay"

echo
echo "== T6: the live root carries the virtual-fs mountpoints =="
# The squashfs -e list drops /dev /proc /sys /run contents; initramfs-tools
# moves the initramfs's virtual filesystems onto ${rootmnt}, so the empty
# dirs must exist in the image or PID 1 dies ("mount point does not exist"
# -> cannot open /root/dev/console -> kernel panic).
SQ="$(sed -n '/^mksquashfs /,/die "mksquashfs/p' "$SCRIPT" | head -20)"
for mnt in dev proc sys run; do
    grep -q -- "-p '${mnt} d " <<<"$SQ" \
        && ok "squashfs recreates /${mnt} as an empty dir" \
        || bad "squashfs does not recreate /${mnt}"
done
# mksquashfs ignores -p placed after -e (the exclude list swallows it) —
# the pseudo-dirs must come first.
p_line=$(grep -n -- "-p 'dev d " <<<"$SQ" | cut -d: -f1)
e_line=$(grep -n -- '-e proc' <<<"$SQ" | cut -d: -f1)
if [[ -n "$p_line" && -n "$e_line" && "$p_line" -lt "$e_line" ]]; then
    ok "-p comes before -e (mksquashfs requires this order)"
else
    bad "-p must come before -e or mksquashfs ignores the pseudo-dirs"
fi
grep -q "squashfs is missing /" "$SCRIPT" \
    && ok "build fails if a mountpoint is missing from the squashfs" \
    || bad "no post-mksquashfs mountpoint guard"
# -e consumes every following argument as an exclude pattern: it must be
# the LAST option or -noappend/-comp xz are silently ignored.
n_line=$(grep -n -- '-noappend' <<<"$SQ" | cut -d: -f1)
if [[ -n "$n_line" && -n "$e_line" && "$n_line" -lt "$e_line" ]]; then
    ok "-noappend/-comp precede -e (not swallowed by the exclude list)"
else
    bad "-e must be the last mksquashfs option or options after it are lost"
fi
SESSION="$(cd "$(dirname "$0")/../.." && pwd)/scripts/iso/lingua-session"
grep -q '/dev/console' "$SESSION" \
    && ok "READY marker is also written to /dev/console" \
    || bad "READY marker only reaches tty1 — boot-test.sh reads serial"
grep -Fq 'console=ttyS0,115200 console=tty0' "$SCRIPT" \
    && ok "tty0 is the last console= (systemd status in the QEMU window)" \
    || bad "tty0 not last: systemd [ OK ] lines stay on the serial console"
grep -Fq '/dev/ttyS0' "$SESSION" \
    && ok "READY marker is written to ttyS0 explicitly" \
    || bad "READY marker relies on /dev/console order — serial boot-test breaks"
grep -Fq 'lingua-session cli' "$SCRIPT" \
    && ok "serial autologin forces CLI (no second X server on ttyS0)" \
    || bad "serial autologin still starts a GUI session on ttyS0"
grep -Fq 'gui|gtk|cli) SESSION="$1"' "$SESSION" \
    && ok "session selector accepts an explicit CLI override" \
    || bad "session selector ignores the serial CLI override"
grep -Fq 'Conflicts=getty@tty1.service' "$SCRIPT" \
    && ok "session unit owns tty1 (getty cannot SIGHUP startx)" \
    || bad "getty@tty1 races the GUI unit and randomly kills it with SIGHUP"
grep -Fq 'StandardOutput=tty' "$SCRIPT" \
    && ok "CLI installer stdout is tty1 (visible in the QEMU window)" \
    || bad "unit stdout is the journal: the CLI wizard is invisible on tty1"
grep -Fq 'READY_FLAG=/run/lingua-ready-printed' "$SESSION" \
    && ok "READY marker is printed once (unit + serial login dedupe)" \
    || bad "tty1 and serial both print READY twice"

echo
echo "== T7: the GTK4 wizard is wired into the live session =="
# The binary alone is not enough: the minbase live root has no libgtk-4,
# and the session scripts used to hardcode the X11 wizard.
grep -q 'LIVE_PACKAGES+=(libgtk-4-1)' "$SCRIPT" \
    && ok "--gtk installs the GTK4 runtime into the live root" \
    || bad "--gtk bundles the binary but not libgtk-4-1 (it cannot start)"
grep -q 'LIVE_PACKAGES+=(dbus dbus-x11)' "$SCRIPT" \
    && ok "--gtk installs dbus (dconf-service cannot configure without it)" \
    || bad "dbus missing: debootstrap aborts configuring dconf-service"
grep -Fq 'lingua.session=gtk) SESSION="gtk"' "$SESSION" \
    && ok "session selector understands lingua.session=gtk" \
    || bad "lingua.session=gtk is not parsed"
grep -Fq 'LINGUA_SESSION="$SESSION"' "$SESSION" \
    && ok "selector passes the chosen GUI to lingua-desktop" \
    || bad "LINGUA_SESSION is not exported"
DESKTOP="$(cd "$(dirname "$0")/../.." && pwd)/scripts/iso/lingua-desktop"
grep -Fq 'GUI=/usr/bin/lingua-gui-gtk' "$DESKTOP" \
    && ok "lingua-desktop selects the GTK4 binary" \
    || bad "lingua-desktop never selects lingua-gui-gtk"
grep -q 'export LINGUA_GUI_BIN=' "$DESKTOP" \
    && ok "desktop hands the chosen binary to the X session" \
    || bad "LINGUA_GUI_BIN is not exported"
DSESSION="$(cd "$(dirname "$0")/../.." && pwd)/scripts/iso/lingua-desktop-session"
grep -Fq 'LINGUA_GUI_BIN:-/usr/bin/lingua-gui' "$DSESSION" \
    && ok "session script honors LINGUA_GUI_BIN (X11 fallback)" \
    || bad "desktop-session still hardcodes lingua-gui"
grep -Fq 'lingua.session=gtk' "$SCRIPT" \
    && ok "ISO boot menu has a GTK4 entry" \
    || bad "no GTK4 boot entry"

echo
echo "== T8: local display console + QEMU pointer =="
# The QEMU window must show boot/systemd/CLI text (fbcon), not stay on
# Limine's last frame while everything prints to the serial console.
KERNEL="$(cd "$(dirname "$0")/../.." && pwd)/scripts/build-kernel.sh"
for sym in FB FRAMEBUFFER_CONSOLE DRM_FBDEV_EMULATION DRM_BOCHS; do
    grep -q "$sym" "$KERNEL" \
        && ok "build-kernel.sh enables CONFIG_${sym}" \
        || bad "CONFIG_${sym} is not requested — no fbcon on the window"
done
CHECKER="$(cd "$(dirname "$0")/../.." && pwd)/scripts/kernel-config-check.sh"
grep -q 'FRAMEBUFFER_CONSOLE' "$CHECKER" \
    && ok "kernel-config-check enforces the framebuffer console" \
    || bad "a config without fbcon would pass the checker"
QEMU="$(cd "$(dirname "$0")/../.." && pwd)/scripts/run-qemu.sh"
grep -Fq 'show-cursor=on' "$QEMU" \
    && ok "run-qemu.sh shows the cursor in the graphical window" \
    || bad "cursor not forced on: QEMU can hide the pointer over the guest"
grep -Fq 'usb-tablet' "$QEMU" \
    && ok "run-qemu.sh uses an absolute USB tablet (visible pointer)" \
    || bad "no usb-tablet: relative PS/2 pointer needs a grab"
grep -Fq -- '-usb -device usb-tablet' "$QEMU" \
    && ok "run-qemu.sh enables the USB bus for the tablet (QEMU 10 default off)" \
    || bad "usb-tablet without -usb fails: no usb-bus on QEMU's default pc"

echo
echo "==============================="
echo "PASS=$PASS FAIL=$FAIL"
exit $((FAIL>0 ? 1 : 0))
