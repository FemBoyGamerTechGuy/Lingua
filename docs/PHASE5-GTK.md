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

Bottom line: bundling the GTK wizard costs ~10-14 MiB on the ISO, not
hundreds. The X11 GUI stays the default until the parity checklist is
done; `--gtk` is opt-in.

## Parity checklist before the X11 GUI is removed

* [x] 12 pages present and driven by the same wizard-core validation
* [x] smoke pipeline runs headless in CI
* [x] last-three-page capture sync fixed — was three stacked bugs (wrong
      socket env, malformed hash JSON, goto-without-rebuild), none of them
      rendering; 12/12 pixel-unique, deterministic across 3 runs
* [ ] real ISO build + boot with the GTK4 wizard (needs the root build
      host; report the ISO size delta)
* [ ] keyboard/click interactivity verified by a human on real hardware
