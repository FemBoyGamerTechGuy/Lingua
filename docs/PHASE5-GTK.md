# Phase 5 — the GTK4 wizard

Decision (recorded in docs/ROADMAP.md, 2026-12-09): GTK4. FDK
(Faded-Dream-Project/FDK) reports "Status: Phase 1 (foundations)" — not
stable, no releases — so the rule picks GTK4. The FDK port stays on the
Later list.

## What exists now

* `gui/wizard-core.c/.h` — the wizard without a toolkit: page flow,
  per-page validation, input staging (passwords hashed at page commit,
  plaintext wiped). 12 unit tests. Both GUIs drive it; an FDK port would
  too.
* `gui/wizard-gtk.c` + `make gui-gtk` (auto-skips when gtk4 is absent) —
  all 12 pages with parity: distro + device presets, NVIDIA choices, repos,
  account + privilege (sudo/doas + passwordless DANGEROUS warning),
  storage stack (LUKS passphrase pair, LVM, btrfs subvols, /home),
  bootloader list, summary, progress. Reuses the shared daemon client.
* `scripts/gtk-smoke.sh` — scripted walk (LINGUA_GTK_SMOKE hook) + PIL
  uniqueness checks, same capture pipeline as the X11 smoke.

## Sandbox specifics (documented for reproduction)

* GTK4 4.18.6 was extracted user-local from Debian .debs (libgtk-4-dev,
  graphene, epoxy, vulkan-loader, openbox for the WM under Xvfb); the
  tarball build on a real host just needs `libgtk-4-dev`.
* Under bare Xvfb: run with `GSK_RENDERER=cairo` (GL renderers cannot
  paint on Xvfb's GLX) and plain `gtk_init()` (no GtkApplication/dbus).
  Real hardware/Wayland uses the default renderer.
* GTK filters synthetic XSendEvent clicks — that is why the smoke drives
  the wizard through the in-process hook instead of the external click
  driver used for the X11 GUI.
* Smoke result in this environment: 12/12 pages captured non-blank; the
  LAST-THREE frames occasionally show the previous page's pixels (a
  cairo-on-Xvfb blit-sync artifact — see "not fully verified" below).

## Size / dependency impact — MEASURED (2026-12-09, squashfs comparison)

Method: full runtime closure of each GUI (binary + every ldd-resolved
.so + GTK share data), squashed with mksquashfs 4.6.1 exactly like
build-iso.sh step 6 does — on the same trixie library versions the
debootstrap userspace uses.

| stack | raw tree | squashfs (gzip) | squashfs (xz) |
|-------|----------|-----------------|----------------|
| X11 wizard (current ISO)  | 6.6 MiB  | 3.2 MiB  | 2.7 MiB  |
| GTK4 wizard (--gtk)       | 45 MiB   | 17.4 MiB | 12.5 MiB |
| **ISO delta (compressed)**|          | **+14.2 MiB** | **+9.9 MiB** |

The earlier "~190 MB" figure was wrong: that was the uncompressed
apt-closure including the gstreamer media backends, not what a
squashfs-packed live image actually costs.

Shrink levers, measured/verified where noted:
- `usr/share/gtk-4.0/emoji` is 6.3 MiB raw (installer UI needs no
  emoji data): dropping it saves ~2-3 MiB compressed. (VERIFIED above:
  the xz numbers already include the drop.)
- `-comp xz` instead of the default gzip for the live squashfs cuts
  the whole userspace ~28% at a small boot-time cost — an ISO-wide
  decision, not GTK-specific.
- Skip `libgtk-4-media-gstreamer` (media playback backend, useless for
  an installer): the closure measured here already excludes it; if the
  real ISO pulls it via recommends, debootstrap `--no-install-recommends`
  or `apt-get --no-install-recommends` keeps it out.
- Fonts are shared: both stacks read the same fontconfig set
  (fonts-dejavu on the ISO) — counted once, not per GUI.

Bottom line: the wizard's own libraries cost ~10-14 MiB, but the full
`--gtk` live ISO costs more because apt also pulls the runtime
dependency chain (dbus for dconf-service, mesa DRI/LLVM for libgl,
adwaita icons, extra fonts). See the real build below. The X11 GUI
stays the default until the parity checklist is done; `--gtk` is
opt-in.

## Real ISO build + boot — MEASURED (2026-12-11)

Built on the root build host with `doas ./scripts/build-iso.sh --gtk`
(trixie userspace, GTK 4.18.6, xz squashfs). The wizard binary
`/usr/bin/lingua-gui-gtk` and `libgtk-4.so.1` are inside the squashfs;
Limine has a `/Lingua Live Installer (GUI, GTK4)` entry (menu #2; the X11
GUI stays #1/default). `lingua.session=gtk` selects it.

| image | bytes | delta |
|-------|-------|-------|
| last non-GTK ISO (pre-fbcon) | 480,188,416 | — |
| final `--gtk` ISO (fbcon kernel) | 540,796,928 | **+60,608,512 (+57.8 MiB)** |

The final image grew 110,592 bytes from the framebuffer-console kernel
(bzImage +106,496); at the same kernel revision the GTK payload itself
is still **+60,497,920 (+57.7 MiB)**. The bigger real delta is the
distro dependency chain, not the wizard: debootstrap pulls
`libgtk-4-1`'s recommends (libgl1-mesa-dri, libllvm19, libgallium,
adwaita-icon-theme, fonts-dejavu-extra) plus `dbus` (dconf-service
cannot configure without a session-bus provider). A
`--no-install-recommends` debootstrap or a slimmer recommends set is
the lever if the size matters.

Boot verification (final 2026-12-11 image): the official ISO was booted
under QEMU/KVM with the default stdvga and `-usb -device usb-tablet`;
Limine entries 1/2/3 were selected over the serial console. Entry 1
(X11): `LINGUA-LIVE-READY (session=gui)`, Xorg using modesetting/bochs
plus `/usr/bin/lingua-gui` on tty1, 1024x768 wizard screendump 100%
non-black. Entry 2 (GTK4): `(session=gtk)`, Xorg plus
`/usr/bin/lingua-gui-gtk`, GTK wizard rendered. Entry 3 (CLI):
`(session=cli)`, `/usr/bin/lingua` on tty1, distro picker visible in
the framebuffer (1280x800, 5.6% non-black). The host GTK window was
captured with `ffmpeg -f x11grab -draw_mouse 1`: the pointer is visible
and moving it changed the map hover (Russia → Turkey). QEMU's HMP
`screendump` omits the cursor layer, so it cannot prove the pointer.
Headless boot-test: BIOS READY 15s, UEFI/OVMF READY 17s.

## Parity checklist before the X11 GUI is removed

* [x] 12 pages present and driven by the same wizard-core validation
* [x] smoke pipeline runs headless in CI
* [x] last-three-page capture sync fixed — was three stacked bugs (wrong
      socket env, malformed hash JSON, goto-without-rebuild), none of them
      rendering; 12/12 pixel-unique, deterministic across 3 runs
* [x] real ISO build + boot with the GTK4 wizard — built, booted, and
      framebuffer-verified; measured ISO delta +60,497,920 bytes
      (+57.7 MiB)
* [ ] keyboard/click interactivity verified by a human on real hardware
