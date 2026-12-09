# Lingua — JSON install profile (schema "1")

A profile is the complete, reproducible description of one install. The GUI
saves it, the CLI exports it, `lingua apply profile.json` replays it, and
`lingua dryrun profile.json` prints the plan without touching anything.

## Full format

```jsonc
{
  "schema": "1",                  // must be "1"
  "distro": "arch",               // debian | ubuntu | arch | fedora | void | nixos
  "release": "rolling",           // trixie / resolute / 45 / 26.11 / rolling ...
  "arch": "x86_64",               // target architecture
  "kernel": "distro",             // "distro" = default kernel; "lts" on Arch
  "mirror": "",                  // "" = default; otherwise a mirror URL that
                                  // overrides the distro default / speed-test

  "locale": {
    "language": "en",             // UI language hint
    "locale": "en_US.UTF-8",      // glibc locale
    "timezone": "Europe/Paris",   // IANA zone
    "country": "FR",              // ISO 3166 code (GUI map selection)
    "keymap": "us"                // console keymap
  },

  "account": {
    "username": "alice",
    "fullname": "Alice Example",
    "password": "$6$…",           // SHA-512 crypt(3) hash — NEVER plaintext
    "setRootPassword": false,
    "rootPassword": "$6$…",       // required when setRootPassword is true
    "autologin": false
  },

  "storage": {
    "mode": "guided",             // guided | semi | manual
    "disk": "/dev/vda",           // target block device
    "luks": false,                // LUKS2 full-disk encryption (phase 3)
    "lvm": false,                 // logical volumes in a "lingua" VG
    "btrfsSubvols": false,        // @ @home @log @snapshots layout (xor lvm)
    "separateHome": false,        // dedicated /home partition or LV
    "swapEnabled": true,
    "swapMiB": 4096,
    // NOTE: the LUKS passphrase is NEVER serialized. It travels over the
    // root-owned socket at install time only; exported profiles keep
    // "luks": true and the operator re-enters the passphrase on apply.
    "partitions": [               // filled by guided planning; required for manual
      { "number": 1, "fs": "vfat",    "mount": "/boot/efi", "sizeMiB": 512,
        "label": "ESP" },
      { "number": 2, "fs": "swap",   "mount": "swap",      "sizeMiB": 4096,
        "label": "swap" },
      { "number": 3, "fs": "ext4",   "mount": "/",         "sizeMiB": 0,
        "label": "root" }        // sizeMiB 0 = rest of the disk
    ]
  },

  "network": {                    // informational for the install itself
    "wifiSsid": "",               // (the installer runs from live networking)
    "wifiHidden": false
  },

  "repos": {                      // meaning is DISTRO-AWARE:
    "nonfree": true,              //  Debian: contrib+non-free+non-free-firmware
                                  //  Ubuntu: restricted
                                  //  Fedora: RPM Fusion free+nonfree
                                  //  Void: void-repo-nonfree
                                  //  NixOS: nixpkgs.config.allowUnfree
    "extras": false,              //  Debian: backports | Ubuntu: universe
                                  //  Fedora: RPM Fusion extras
                                  //  Void: void-repo-multilib
    "multilib": false,            //  Arch: [multilib]
    "testing": false              //  Arch: [extra-testing]+[core-testing]
                                  //  Fedora: RPM Fusion testing
                                  //  Ubuntu: proposed
                                  //  NixOS: unstable channel
  },

  "nvidia": {
    "driver": "open",             // none | proprietary | open
                                  // | legacy-390 | legacy-470 | nouveau
    "modeset": true,              // required true for "open"
    "openReadonly": true          // GSP firmware mount option set
  },

  "desktop": {
    "desktop": "plasma",          // none gnome plasma xfce lxqt cinnamon mate
                                  // budgie hyprland sway i3
    "displayManager": "sddm"      // gdm sddm lightdm none
  },

  "boot": {
    "bootloader": "limine",       // grub | limine | systemd-boot | efistub
                                  // (systemd-boot/efistub are UEFI-only and
                                  //  rejected on BIOS firmware)
    "firmwareUpdates": true       // CPU microcode etc.
  },

  "misc": {
    "hostname": "lingua-box",
    "ssh": false
  }
}
```

## Validation rules (enforced before anything is touched)

1. `schema` must be `"1"`.
2. `distro` must be one of the six known ids.
3. `username` must match what `useradd` allows and must not be `root`.
4. A password must exist (user hash, or root password when the user has
   none... actually: user hash required, root hash required only if
   `setRootPassword`).
5. `storage.disk` must be an existing `/dev/` block device, not the
   installer's own medium, and at least the distro minimum (8–15 GiB).
6. UEFI: a `vfat` partition mounted at `/boot/efi` must exist (guided mode
   creates it automatically).
7. BIOS: `systemd-boot`/`efistub` are refused — only `grub` and `limine`.
8. `nvidia.driver`:
   * `open` requires `modeset: true`;
   * `proprietary`/`open`/`legacy-470` require the distro's non-free repo
     toggle (`repos.nonfree`) — the error quotes the (i) marker text;
   * `legacy-390` is only offered on Void, Debian and Ubuntu.
9. Manual mode needs at least one partition, exactly one `/`, at most one
   swap, one ESP and one /home. LVM and btrfs subvolumes are mutually
   exclusive; btrfsSubvols needs a btrfs root in manual mode; LUKS needs a
   passphrase (socket-side check — an exported profile re-prompts on apply).
10. A desktop choice needs a display manager (or `none` for DE-less).

## Distilled example (Arch + Plasma + NVIDIA open)

```json
{
  "schema": "1",
  "distro": "arch",
  "release": "rolling",
  "arch": "x86_64",
  "kernel": "distro",
  "locale":  { "language": "en", "locale": "en_US.UTF-8",
               "timezone": "Europe/Paris", "country": "FR", "keymap": "us" },
  "account": { "username": "alice", "fullname": "",
               "password": "$6$salt$hash…", "setRootPassword": false,
               "autologin": false },
  "storage": { "mode": "guided", "disk": "/dev/vda", "luks": false,
               "swapEnabled": true, "swapMiB": 4096, "partitions": [] },
  "network": { "wifiSsid": "", "wifiHidden": false },
  "repos":   { "nonfree": false, "extras": false, "multilib": true,
               "testing": false },
  "nvidia":  { "driver": "open", "modeset": true, "openReadonly": true },
  "desktop": { "desktop": "plasma", "displayManager": "sddm" },
  "boot":    { "bootloader": "limine", "firmwareUpdates": true },
  "misc":    { "hostname": "lingua-box", "ssh": false }
}
```

## Generating a password hash

The profile stores `crypt(3)` SHA-512 hashes. Generate one:

```sh
openssl passwd -6
# or
mkpasswd -m sha-512
```

The CLI wizard hashes interactively and never writes plaintext to disk;
NixOS installs get `initialHashedPassword` in the generated
`configuration.nix`.

## Ready-made profiles

See `profiles/` — one per distro (Debian/GNOME, Ubuntu/GNOME, Arch/Plasma,
Fedora/KDE, Void/GNOME, NixOS/console). Every file loads with
`lingua dryrun profiles/<file>.json`.
