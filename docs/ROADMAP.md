# Lingua — roadmap

## Phase 1 — backend (done, this repo state)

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

## Phase 2 — GUI

* [ ] GTK4/libadwaita wizard, unprivileged, driving `linguad` (see
      docs/PHASE2-GUI.md): map-based country/timezone, distro-aware pages,
      NVIDIA info popovers, storage editor, progress view
* [ ] ISO flavor that boots straight to the GUI session (Wayland +
      labwc/gnome-shell minimal)
* [ ] `hash_password` IPC op so the GUI never handles hashing locally

## Phase 3 — hardening & depth

* [ ] LUKS full-disk encryption UI out of beta (plumbing exists)
* [ ] LVM, btrfs subvolume layouts, /home separation
* [ ] Mirror selection/speed test per distro; offline cache of the catalog
* [ ] JSON parser depth cap (DoS hardening), socket restricted to a group
      on multi-user systems
* [ ] Post-install first-boot adjustments (locale regeneration edge cases,
      initramfs regeneration on distro upgrades)
* [ ] aarch64 ISOs (engines already take the arch into account)
* [ ] Steam Deck / handheld presets (fractional scaling, session choices)

## Phase 4 — "universal" stretch

* [ ] More distros via engine table: openSUSE (zypper), Alpine (apk),
      Gentoo (quickstage) — the catalog/engine interfaces are ready for them
* [ ] Unattended fleet installs: profile + signed channel, PXE boot of Lingua
* [ ] Restore/migrate mode: reuse the same engine stack to transplant an
      existing install to new hardware

## Non-goals

* Calamares modules or C++/QML — we own the stack.
* Installing from ISO-local packages — network mirrors only, always.
* Running on bare metal before the QEMU matrix is fully green.
