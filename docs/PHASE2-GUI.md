# Lingua — phase 2: the GUI

Phase 1 delivered the backend, the JSON profile and the wire protocol. The
phase-2 GUI is an **unprivileged GTK4/libadwaita client** that renders the
same wizard the CLI has, for the "easy and intuitive" audience. No Calamares
— we talk to our own backend.

Reference client today: `bin/lingua-gui-demo` (prints every IPC exchange) and
`docs/PROTOCOL.md`.

## Page flow (Calamares-style, but ours)

1. **Welcome** — `ping` (version), `vm_guard` (red banner if not a VM),
   language picker (`locale.language`).
2. **Network** — `net_online`; else Wi-Fi list from `wifi_scan` (signal bars,
   lock icons for secured networks), password entry → `wifi_connect`.
   Ethernet just works via DHCP on the live system.
3. **Location** — world map (SVG). The user clicks the country they live in
   (or types its name — searchable list from `countries`). The zone for that
   country loads via `zones_for`; multi-zone countries get a short radio list
   (Europe/Paris for FR, America/New_York… for US). No images for distros —
   text only, per project policy; the map itself is the one graphic.
4. **Distro** — cards from `distros`: Debian, Ubuntu, Arch, Fedora, Void,
   NixOS with release dropdowns. Selection re-populates every later page
   (repos, drivers, desktops) — distro-aware, never all-at-once.
5. **Desktop** — `de_list` cards (GNOME, Plasma, Xfce, …) with the distro's
   display manager shown as the subtitle. "No desktop" for servers.
6. **NVIDIA** — radio list from `nv_choices`. Each row: name, one-line
   "cards served" text, ⓘ info popover with the long `explain` text, and a
   `[Recommended]` badge on the distro's default. Modeset checkbox with a
   recommendation note (required for the open module — enforced).
7. **Repositories** — `repos_for` checkboxes. Each has an (i) popover with
   `desc`; rows with `neededForNvidia` show an inline
   "needed for NVIDIA drivers" tag so users know what enables their GPU.
8. **Accounts** — username/full name/password (with strength meter),
   optional root password, hostname, autologin toggle.
9. **Storage** — disk cards from `disks_list` (size, model, red "this is the
   installer medium" refusal), partitioning mode:
   * *Guided*: shows the planned layout table (ESP/swap/root) read-only.
   * *Semi-guided*: same table with editable sizes.
   * *Manual*: partition editor (mountpoint/fs/size rows).
   Plus swap size and LUKS (beta) toggle.
10. **Bootloader** — GRUB, Limine, and on UEFI also systemd-boot/EFISTUB;
    filtered by `distros` → `uefi` so BIOS never shows UEFI-only options.
    Short help text: "BIOS support is limited to GRUB and Limine".
11. **Summary** — everything in plain text, "Install now" with a typed
    confirmation for destructive modes.
12. **Progress** — `install_status` polling; log lines stream into a
    scrolled window; cancel button until the final phase.

## GUI toolkit decision

* **GTK4 + libadwaita** (matches GNOME/Adwaita styling users expect,
  first-class Wayland, small memory footprint). Flatpak-free — the GUI runs
  from the live ISO.
* Map: bundled SVG world map (public domain, e.g. simplemaps community map)
  with country → ISO code hit-testing; zoom/pan via GTK gestures.
* The GUI **never links any backend code** — it speaks the socket protocol
  only (keeps the privilege split real and makes the GUI testable offline
  with a mock daemon).

## Unattended/GUI bridge

* "Save this install as JSON" button → `profile_save` (writes /tmp; user
  copies to a USB stick from the file manager).
* "Load profile" opens a JSON profile, fills every page, validation runs on
  each page — the same file `lingua apply` uses headless.

## Why not Calamares?

Calamares is a great installer *framework* with its own module system and
C++/QML stack. Lingua's design (distro-agnostic engine table, hash-only
profiles, socket-privileged split) is small enough to own end-to-end, and
owning it means the CLI, GUI and JSON modes share one brain. We borrow the
UX ideas (map, summary, guided storage) — not the code.
