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
* [ ] Check the ISO still builds and boots with GTK4; report the size
      increase — preliminary numbers in docs/PHASE5-GTK.md (~190 MB
      library closure); real ISO build needs the root build host.

Later (unscheduled):

* [ ] FDK port of the GUI, once FDK declares itself stable/finished.

## Phase 6 — fixing and quality updates

* [ ] Bug fixes, hardening and cleanup across backend/engines.
* [~] Known build-iso.sh problems — ALL FIXED (cacd818): live-root kept
      between runs (+ --clean for full rebuild), mkinitramfs pinned to
      7.3.8 + our modules inside the live chroot, run/ created before the
      marker, xbps/nix checks look at staged binaries + a persistent
      build/cache (nix copy failure aborts), all `|| true` replaced with
      per-step die(), preflight host-tool check, plus a 6th bug found
      while testing (five undefined variables under set -u — the script
      died at line 33 before doing anything). `[~]` because the full
      root build + boot still needs a real host (the user runs it).
* [ ] Docs pass (README rewrite, JSON-SPEC/PROTOCOL/ARCHITECTURE/SECURITY
      in sync with reality), test coverage for everything added in 3-5.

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
