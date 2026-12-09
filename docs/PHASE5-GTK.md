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

## Size / dependency impact (preliminary, honest numbers pending a real ISO build)

Linking `lingua-gui-gtk`: binary 105 KB (vs 16 KB for the X11 wizard —
it dynamically links libgtk-4). Runtime closure adds ~190 MB of shared
libraries to the live ISO (libgtk-4-1 + common + gstreamer media). The
live ISO would grow accordingly; the X11 GUI stays the DEFAULT until the
parity checklist below is done, so the ISO is unchanged for now.

## Parity checklist before the X11 GUI is removed

* [x] 12 pages present and driven by the same wizard-core validation
* [x] smoke pipeline runs headless in CI
* [ ] last-three-page capture sync fixed (cairo/Xvfb artifact)
* [ ] real ISO build + boot with the GTK4 wizard (needs the root build
      host; report the ISO size delta)
* [ ] keyboard/click interactivity verified by a human on real hardware
