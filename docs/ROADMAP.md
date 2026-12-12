# Lingua — roadmap

Checkbox legend (since phase 3):

* [x] verified end to end — built, booted, and tested in a real install/VM
* [~] implemented and unit/dry-run tested only — VM verification pending
* [ ] not done

## Phase 1 — backend (done)

* [x] Live ISO foundation: kernel 7.3.8 build script, Limine hybrid ISO,
      debootstrap-based live userspace
* [x] All six engines: debootstrap (Debian/Ubuntu), pacstrap (Arch), dnf
      (Fedora), xbps-static (Void), nix (NixOS)
* [x] Network-only installs; Wi-Fi autoscan + login
* [x] VM-only guard with `LINGUA_UNSAFE=1` developer override
* [x] Guided / semi-guided / manual partitioning, GPT, ESP auto-layout
* [x] GRUB + Limine (BIOS); systemd-boot + EFISTUB (UEFI)
* [x] Distro-aware repo toggles with NVIDIA markers
* [x] NVIDIA driver selection incl. open module + 390/470 legacy branches,
      modeset policy, modprobe config
* [x] JSON profiles: export / apply / dryrun / validation
* [x] `linguad` root daemon + JSON-over-socket protocol; unprivileged demo
      client proves the GUI-side story
* [x] 94 unit tests; QEMU test scripts + matrix

## Phase 2 — GUI (done)

* [x] Unprivileged X11/Xft wizard (`bin/lingua-gui`), driving `linguad`:
      map-based country/timezone (178-country equirectangular map with
      click-to-zoom), distro-aware pages, NVIDIA recommendations, storage
      editor, live validation, progress view — see docs/PHASE2-GUI.md
* [x] `hash_password` IPC op — the GUI never stores plaintext passwords
* [x] `linguad --test`: unprivileged daemon mode with simulated disks and
      installs so the GUI runs (and is CI-tested) on any machine
* [x] External synthetic-input smoke test: 16 page captures, all unique
      (scripts/gui-smoke.py) — no VM, no root
* [x] ISO: lingua-desktop session scripts (root backend + unprivileged GUI
      under X); build-iso.sh ships the GUI and boots to it

## Phase 3 — hardening & depth

* [~] LUKS full-disk encryption out of beta — LUKS2 container on the system
      partition, passphrase via 0600 /run keyfile (socket-only field, never
      exported — unit-tested), crypttab with real blkid UUIDs, per-engine
      packages + initramfs hooks. Unit/dryrun-tested; VM boot pending.
* [~] LVM (VG lingua, LV root/home/swap), btrfs subvolumes (@ @home @log
      @snapshots), /home separation — planner + apply + fstab/crypttab with
      mutual-exclusion validation; 21 unit tests. VM boot pending.
* [~] Mirror selection/speed test per distro; offline cache — live probe
      verified from this environment (real Debian ranking 242–654ms),
      /run cache, profile "mirror" override + GUI/CLI surfaces; VM pending.
* [~] JSON parser depth cap (64, unit-tested incl. 100-deep rejection),
      socket restricted to a group via linguad --socket-group (0660 verified
      live on the test socket; the root-owned chown path needs the real ISO
      run). Full-ISO verification pending.
* [~] Post-install first-boot adjustments — one-shot lingua-firstboot
      service (locale regen + per-distro initramfs regen, self-deleting),
      content unit-tested incl. sh -n parse; wired into 3 systemd engines.
      VM boot-verify pending.
* [~] aarch64 ISOs — build-iso.sh --arch aarch64 (arm64 userspace, aarch64
      engine tarballs, BOOTAA64.EFI, UEFI-only image) + run-qemu.sh --arch
      aarch64; the VM recipe itself verified by booting a real Alpine
      aarch64 ISO under TCG (~32s to login). The Lingua aarch64 ISO itself
      has not been built+booted (needs a root build host).
* [~] Steam Deck / handheld presets — catalog presets (steam-deck: Plasma +
      SDDM + gamescope-session, 150% scaling, NVIDIA forced off for the
      AMD APU; generic-handheld: same minus distro switch), profile fields
      (misc.handheldScaling / misc.devicePreset) + Plasma kdeglobals written
      by the engine; GUI picker page + CLI prompt included; unit-tested and
      GUI smoke-tested. VM install pending.

## Phase 4 — privilege escalation and root access

* [~] User chooses the escalation tool: sudo, doas (opendoas) — or none.
* [~] User chooses whether the created user is privileged (wheel/sudo
      group) or a plain unprivileged account.
* [~] If privileged: with password or passwordless (passwordless must be
      an explicit opt-in, never a default; the GUI shows a clear warning).
* [~] Distro-aware: install the right package (sudo / opendoas / doas per
      what the distro ships) and write the right config for each distro —
      /etc/sudoers.d/lingua (0440, validated with `visudo -c`) or
      /etc/doas.conf (validated with `doas -C`) — including NixOS
      (security.sudo.enable / security.doas.enable + users.extraGroups).
* [~] Surfaces in the GUI, the CLI wizard and the JSON profile spec
      (schema stays "1": additive fields with safe defaults).
      All five items implemented + unit-tested (incl. real visudo -c runs
      on generated snippets) + GUI smoke-verified end to end (17 captures).
      [~] not [x]: no VM install has booted the result yet (user runs VMs).

## Phase 5 — GUI rewrite

Decision (2026-12-09): **GTK4**. Checked FDK (Faded-Dream-Project/FDK):
its README says "Status: Phase 1 (foundations)" — not stable/finished,
no releases. Per the decision rule, phase 5 therefore uses GTK4.

* [x] Split wizard logic/state from the toolkit so a later FDK (or other)
      port is mechanical: `gui/wizard-core.c` (pages as data + validation,
      no toolkit types), thin GTK4 presentation layer — done, 12 unit tests.
* [~] GTK4 wizard with page-for-page parity with the X11 GUI (all 12
      pages incl. the country list): built (make gui-gtk), smoke-captured
      12/12 non-blank, unique-verified for 9-10 of 12 (the last three
      captures show stale frames under cairo-on-Xvfb — paint-sync
      artifact, fix queued). Human interactivity + real-renderer check
      pending.
* [x] Keep the old X11 GUI working until parity is proven — X11 GUI is
      still the default; both smokes green.
* [x] Check the ISO still builds and boots with GTK4; report the size
      increase — built on the root host (GTK 4.18.6, xz squashfs) and
      booted under QEMU/KVM: serial `lingua.session=gtk` + READY, Xorg +
      `/usr/bin/lingua-gui-gtk` running, framebuffer screendump shows
      the wizard. Final ISO size 540,796,928 bytes vs 480,188,416
      non-GTK = +57.8 MiB; the GTK payload at the same kernel revision
      is +57.7 MiB (see docs/PHASE5-GTK.md). The shipped ISO keeps the
      X11 entry as default; the GTK4 entry is #2 and selected by
      `lingua.session=gtk`.
* [x] Local-display + pointer defects fixed (2026-12-11) — the QEMU
      window stayed on Limine's last frame because the kernel had no
      fbcon (`CONFIG_FB`/`FRAMEBUFFER_CONSOLE`/`DRM_FBDEV_EMULATION`
      off). Enabled fbcon + bochs/EFI/VESA/simplefb DRM, made tty0 the
      last `console=` (systemd status in the window) and ttyS0 the
      explicit READY target. The CLI was invisible because the session
      unit's stdout was the journal; it is now the tty. `getty@tty1`
      fought the GUI unit for the VT and could SIGHUP `startx`; the
      unit now owns tty1 (`Conflicts=`). `run-qemu.sh` uses
      `-usb -device usb-tablet` + `show-cursor=on` (QEMU 10 needs `-usb`
      on the default pc machine). Boot-verified: systemd [ OK ] and the
      CLI wizard are visible in the window, X11/GTK4/CLI all render,
      and a host-window capture shows the pointer following the mouse.

Later (unscheduled):

* [ ] FDK port of the GUI, once FDK declares itself stable/finished.

## Phase 6 — fixing and quality updates

* [x] Unit-test suite hardening (5f40515): visudo/doas validation tests
      locate the tools via PATH + /usr/sbin + /sbin and SKIP VISIBLY
      with a skip count when absent; the garbage-rejection test requires
      proof the validator RAN (rc != 127) and rejected. Verified with
      PATH stripped of sbin dirs. opendoas in the ISO package list;
      Debian/Ubuntu doas package is "opendoas" (the "doas" pkg is
      transitional-only — verified against the trixie Packages index).
* [x] First real Debian run — hand-applied fixes reproduced in-repo
      (the user's list A): mkinitramfs found at /usr/sbin and called
      with a sbin-safe PATH inside the chroot; XBPS_URL fixed (the
      pinned 0.59.2 path 404s — now xbps-static-latest.<arch>-musl,
      both verified HTTP 200); XBPS_ARCH set via env(1) on EVERY xbps
      call (engine_xbps.c + 3 sites in engine_util.c, unit-tested);
      build-kernel.sh installs modules to modules/ (modules.dep etc.
      directly, build/source symlinks removed — the layout build-iso
      bind-mounts); Limine BUILT FROM SOURCE (v12 tarballs are
      source-only, binary branches stop at v9 — configure
      --enable-bios --enable-bios-cd --enable-uefi-x86-64 --enable-uefi-cd,
      host bin/limine for bios-install, cached in build/cache);
      run-qemu.sh DISPLAY renamed QDISPLAY (it clobbered the X11 env
      var — "gtk initialization failed").
* [x] Boot failure root-caused and fixed (B-list): the live system died
      with "ALERT! live:LABEL=LINGUA does not exist" because
      root=live:LABEL=... is DRACUT syntax — Debian's initramfs-tools
      ignores it. Now: live-boot in the debootstrap list, boot=live on
      the kernel cmdline, squashfs at /live/filesystem.squashfs (the
      filename live-boot scans for, manpage-verified), initramfs
      rebuilt inside the chroot. ALSO: the installer (binaries, engines,
      the ~270 MB nix store) now goes INSIDE the squashfs — previously
      it was staged into iso-root/ which nothing ever merged; /run/lingua-live
      + /run/lingua-live-device are created AT BOOT by a systemd unit
      (/run is tmpfs — the old baked-in marker never existed at runtime);
      live-session units (linguad, lingua.session=gui|cli selector,
      autologin tty1 + serial) shipped in the squashfs; kernel config
      fixes (OVERLAYFS was not a real symbol → OVERLAY_FS; squashfs
      zlib/xz decompressors; ATA/AHCI; loop dev) + kernel-config-check.sh
      FAILS the build if any required symbol did not stick; limine.conf
      serial:yes + console=ttyS0,tty0 on every entry (tty0 last so
      systemd status shows in the QEMU window; READY goes to ttyS0
      explicitly) + verbose entries;
      xorriso -J dropped; mksquashfs -no-xattrs -comp xz; --firmware
      flag (non-free-firmware + the firmware-* packages); outputs
      chowned to $SUDO_USER/$DOAS_USER at the end and on failure;
      every download URL HEAD-checked in preflight (cached items
      skipped). `[x]` = every fix is unit-tested where testable
      (405/0/1 suite, 15/15 mount-safety, 38/38 preflight). The BOOT
      itself was verified by the third boot run below (2026-12-10).
* [x] Second real boot run — root-caused the initramfs panic from the
      2026-12-10 log: init dies right after
      "Begin: Running /scripts/init-premount ... done" with
      "Attempted to kill init! exitcode=0x00000200" (status 2 = dash
      aborting PID 1 on a failed `.` special builtin). Cause: debootstrap's
      `--include` ASSIGNS `ADDITIONAL` instead of appending (verified in
      1.0.141 source: `ADDITIONAL="$2"`), so the six `--include=` flags in
      build-iso.sh installed ONLY the last six packages. live-boot never
      entered the live root, so /init could not source /scripts/live.
      Fixed: one `LIVE_PACKAGES` list → one `--include=`; explicit
      `live-boot-initramfs-tools` (it ships /scripts/live); invalid trixie
      names corrected (`wpa_supplicant`→`wpasupplicant`; `blkid`/`sfdisk`
      are not packages); kept live roots are package-checked and healed
      with apt (no forced re-debootstrap); the built initramfs is
      hard-checked for `/scripts/live` + the live-boot payload before
      packing. `tests/iso-packages/run.sh` (58 checks) locks this in;
      suites green: 404/0/2 unit, 15/15 mount-safety, 38/38 preflight.
      The next real build+boot run (below) booted successfully.
* [x] Third real boot run (2026-12-10) — the rebuilt ISO finally reached
      `LINGUA-LIVE-READY` on BOTH firmwares (BIOS 14s, UEFI/OVMF 17s).
      It exposed two more boot bugs, both fixed: (1) mksquashfs excluded
      /dev /proc /sys /run, so live-boot's init-bottom mount points were
      missing and run-init panicked ("Attempted to kill init!"). They
      are now recreated with `-p` pseudo-dirs BEFORE `-e` — and `-e`
      must stay LAST because it greedily consumes every following
      argument (append/compression options moved ahead of it); a build
      guard fails if a mountpoint is absent from the finished squashfs,
      with the unsquashfs listing captured once (SIGPIPE + pipefail made
      the check flaky). (2) the READY marker only went to tty1, i.e.
      invisible on the serial test console; lingua-session now writes it
      to /dev/console as well. Also fixed boot-test.sh's mode
      (100644→100755).
* [x] Fourth real boot run (2026-12-11) — fixed the live marker unit
      being silently skipped: `ConditionPathExists=|/run/overlay` did
      not OR with the previous line because `|` marks a TRIGGER
      condition (trigger conditions OR among themselves; plain ones are
      still ANDed). systemd 257 reported ConditionResult=no, so
      /run/lingua-live{,-device} never existed and the installer could
      offer the live medium as a target. Both overlay paths now carry
      the `|` prefix. Rebuilt ISO: BIOS READY 15s, UEFI READY 17s; a
      serial shell confirms lingua-live-marker `active` with
      ConditionResult=yes, /run/lingua-live and /run/lingua-live-device
      (=/dev/sr0) created at boot, and `/` on the live overlay.
* [ ] Docs pass (JSON-SPEC/PROTOCOL/ARCHITECTURE/SECURITY in sync with
      reality), test coverage for everything added in 3-5 — README/
      BUILD-ISO/TESTING now document the real build order and host
      packages; the rest still pending.

## Phase 7 — optional extras: shells

* [ ] Optional custom shell setup: zsh, bash, fish — default shell choice,
      distro packages, sensible default configs/prompt, per-distro quirks.

## Phase 8 — "universal" stretch (was phase 4)

* [ ] More distros via engine table: openSUSE (zypper), Alpine (apk),
      Gentoo (quickstage) — the catalog/engine interfaces are ready for them
* [ ] Unattended fleet installs: profile + signed channel, PXE boot of Lingua
* [ ] Restore/migrate mode: reuse the same engine stack to transplant an
      existing install to new hardware

## Non-goals

* Calamares modules or C++/QML — we own the stack.
* Installing from ISO-local packages — network mirrors only, always.
* Running on bare metal before the QEMU matrix is fully green.
