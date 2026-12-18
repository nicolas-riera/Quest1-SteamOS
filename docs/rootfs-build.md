# Toward a reproducible SteamOS image (holo.img)

The releases ship the boot image only. The system itself, `/data/steamos/holo.img`, was
assembled by hand on the development headset between 2026-10-05 and 2026-10-07. This page
lists what went into it, which parts can be rebuilt from public sources, and how a release
could install it. Offline notes: nothing here has been run yet.

## What is in the current image

| Layer | Source | Public | How it got there |
| --- | --- | --- | --- |
| Holo Core aarch64 | `holo-packages.steamos.cloud/holo-core-aarch64-preview/mash-20251118.3/system.rootfs.zst` | yes | `tools/mkholo.sh` (ext4, no `metadata_csum`, mountable by kernel 4.4) |
| Native boot setup | `device/native-setup.sh`, `device/firstboot.sh` | yes | run in a chroot from Android (`device/enter.sh`) |
| Packages | Holo repositories (pacman) | yes | see the list below |
| libhybris | `github.com/libhybris/libhybris` + `Halium/android-headers` (halium-11.0, version set to 10) | yes | built on the headset, prefix `/opt/hybris` |
| bionic TLS shim | `src/bionictls` | yes | built on the headset |
| Android blobs and HALs | the headset's own `system_a` / `modem_a`, mounted read-only | no, never copied | `device/holo-android-blobs.sh`, `holo-android-hals.sh`, `holo-android-modem.sh` |
| Monado | `gitlab.freedesktop.org/monado/monado` @ `cfa6078` + `src/monado/quest1-monado.patch` | yes | built on the headset, `device/holo-monado.sh` |
| Wi-Fi, memory | `device/holo-wifi.sh`, `device/holo-perf.sh` | yes | run on the headset |
| Identity | `device/holo-identity.sh` (os-release says SteamOS, host name `oculus-quest`) | yes | run on the headset |
| x11vnc | LibVNCServer 0.9.15 + x11vnc 0.9.17 | yes | built on the headset (`-DCMAKE_POLICY_VERSION_MINIMUM=3.5`) |
| xscreen, Steam session | `src/xscreen`, `device/holo-steam-session.sh` | yes | built on the headset |
| Vulkan shim and SteamVR layer | `src/vklayer-steamvr` | yes | cross-built in WSL |
| SteamVR driver | `src/steamvr-quest1` | yes | cross-built in WSL |
| gtk2 (for `steamui.so`) | the Steam Frame rootfs | **no** | copied to `/usr/local/lib` |
| Steam client (arm64) | the Steam Frame's `steam.tar.zst` | **no** | unpacked in `~steamos/.local/share/Steam`; it then updates itself |
| SteamVR 2.19.3 (arm64) | the Steam Frame's `/opt/steamvr` (0.5.9, OTA; 2.17.10 from the 0.3.0 recovery image also works) | **no** | copied to `/opt/steamvr`; the Quest 1 edits and `steamvr-q1` by `device/holo-steamvr.sh` |

### Packages installed with pacman

Explicitly installed packages on the development headset (`pacman -Qqe`, 2026-11-03); the rest
comes in as dependencies.

`alsa-lib alsa-utils archlinux-keyring at-spi2-core base-devel ca-certificates
ca-certificates-utils cmake dracut eigen gamescope gdb gdk-pixbuf2 git glslang
gst-plugins-base gst-plugins-good hidapi ibus iproute2 iw libbsd libcups libdrm libglvnd
libjpeg-turbo libpipewire libpulse libva libvdpau libvpx libxcursor libxdamage libxrandr
linux lsof mesa-utils meson networkmanager ninja openal openssh openxr pipewire
pipewire-alsa pipewire-pulse python python-jinja sdl2-compat shaderc upower vulkan-headers
vulkan-icd-loader vulkan-tools wayland wayland-protocols wireplumber wpa_supplicant
xorg-server-xvfb xorg-xauth xorg-xdpyinfo xorg-xset xorg-xwd xorg-xwininfo`

### libhybris configuration

```sh
./configure --prefix=/opt/hybris --enable-arch=arm64 --enable-adreno-quirks --enable-wayland \
  --with-android-headers=/opt/hybris/include/android \
  --with-default-hybris-ld-library-path=/vendor/lib64/egl:/vendor/lib64/hw:/vendor/lib64:/system/lib64:/apex/com.android.runtime/lib64/bionic
make CFLAGS="-g -O2 -DVK_ENABLE_BETA_EXTENSIONS"
```

## Still only on the headset

Checked 2026-11-03 against the headset (services, `/usr/local`, `/etc` drop-ins, `/opt/steamvr`):
everything the system needs now comes from a script in `device/`, a `src/` tree, or the Monado
patch. What stays on the headset only:

- the user's own SteamVR and Steam settings (tint, colors, room view, time zone);
- development helpers and logs in `/root` (test scripts, binary backups, captures);
- libhybris: no local change (`git -C /root/libhybris status` lists only the autotools
  `COPYING`/`INSTALL` it generates).

2026-11-21: that check missed what is not a file our scripts write: the `/system` mount point and the `/vendor`
link (made by `device/enter.sh` in the Android-chroot days) and `/etc/quest1-tracking` (a hand-run
`holo-android-tracking meta-on`). The first outside install failed on the first of them; all three are now made by
`device/` scripts (installer/README.md, "To check on the headset").

2026-12-18 (issue #114): `systemd-networkd-wait-online.service` was masked by hand on the development headset
(2026-10-05), and no script did it. Holo's preset enables it, and it waits for usb0, systemd-networkd's only link,
which has no carrier on a wireless boot: a fresh image would wait out its 120 s timeout before anything ordered after
`network-online.target`. `device/holo-wifi.sh` masks it now (`tests/test_boot_network.py`).

## Logs (2026-12-18, issue #116)

Nothing we log may fill the storage or the RAM over months of use. Measured after a boot of more than a day:

| Log | Where | Cap |
| --- | --- | --- |
| the journal (our services' output, Meta's Android logs through fakelogd, the kernel) | RAM (`Storage=volatile`) | 64 MB (`device/native-setup.sh`) |
| the Vulkan layer, one file per program (`/tmp/quest1-compat-<program>.log`) | RAM (`/tmp`) | **none before**: vrcompositor's reached 66 000 lines, 6.5 MB, in a day; now 1 MB, then one older copy (`quest1_logcap.h`) |
| the map events (`/var/log/quest1-map.log`, fakelogd, q1trackd) | disk | 4 MB and one older copy |
| the sleep log (`/userdata/quest1-sleep.log`) | disk | ~64 kB (the oldest lines go) |
| core dumps (`/var/lib/q1-cores`) | disk | the last 4 |
| Steam's and SteamVR's own logs (`~steamos/.local/share/Steam/logs`) | disk | Valve's: 8 MB a file and one `.previous`, 175 MB in all here |

Development logs had piled up on `/userdata` (memory, stream and night logs of past benches, ~45 MB) and in `/tmp`
(the layer's logs of test programs): deleted, and AGENTS.md section 6 now asks to delete them at the end of the work.

One switch, `quest1-log on|off|status` (`device/q1-log.py`, installed by `device/holo-logs.sh`, its setting in
`/etc/quest1/log.conf`, on by default). Off: the 15 services we start that write to the journal (fakelogd, Monado,
SteamVR, q1handsd, Steam and the shims in its programs, q1trackd, the room view's provider and the others, listed in
`q1-log.py` with their volume) get a `LogLevelMax=notice` drop-in, which keeps every plain output line out of the
journal from their next start, and the layer logs nothing from the next program start. A journal-wide
`MaxLevelStore=` was not used: `holo-android-tracking.sh` waits for a line of android-ovrstub's output, which stays on,
like the map events (fakelogd writes them to their file, not through the journal) and the sleep log.
Checked on the headset: off, then SteamVR and Steam restarted, 0 lines from either in the journal and the layer's
files no longer grew (vrcompositor's, the webhelper's); on again after the same restarts, 314 and 159 lines in the
next two minutes, and vrcompositor's 6.8 MB file moved to `.1` at its first line, a new one started.
`tests/test_log_switch.py` and `src/vklayer-steamvr/test_logcap.c` test both sides.

Who sets it (same day, the owner's request): the install, and SteamVR's "Oculus Quest" page.
- The install: `installer/build_image.py --logs on|off` writes `/etc/quest1/log.conf` into the image before the
  install scripts run (`holo-logs.sh` keeps a setting already there). Off by default and in the app's normal install
  (`installLogs` in `app/install.go`); on for a closed-testing install (issue #75), whose testers send their logs.
  Without any setting (a headset set up by hand, like the development one) it is on.
- The page: a "Logs" toggle. The driver shows the system's setting there, read again at each settings poll (twice a
  second), so `quest1-log` on the command line shows on the page too; a change on the page goes to `/tmp/quest1-logs`
  (user steamos), which `q1-log.path` hands to `quest1-log follow` (root: only "on" or "off" is taken).
  Checked on the headset, with the driver built there: the page showed on, as the setting; `quest1-log off`: the page
  off within the poll (SteamVR then drops the key from `steamvr.vrsettings`, off being the default); "on" written to
  `/tmp/quest1-logs` as steamos: the setting on, its 15 drop-ins removed, the page on again. A click on the page
  itself is still to be checked worn.

## Proposed build

1. **Base image in CI.** GitHub's `ubuntu-24.04-arm` runners are arm64, so the Holo rootfs
   can run in a plain chroot or `systemd-nspawn` without emulation. Unpack
   `system.rootfs.zst` into an ext4 image (`tools/mkholo.sh`), run `native-setup.sh` and
   `firstboot.sh`, install the packages, then build libhybris, Monado, x11vnc, xscreen and
   our libraries inside it. Everything in that image is public.
2. **What cannot be redistributed** (Steam client, SteamVR, gtk2) stays out. The image
   would boot to the 3DoF OpenXR runtime, Wi-Fi and SSH. The user then adds Steam and
   SteamVR from their own copies, with a script in the image.
3. **Size.** The image holds about 2.2 GB of data. Compressed with zstd it should stay under
   GitHub's 2 GiB limit per release file. Splitting it is the fallback.

## Installing it without Android root

The boot image already mounts `userdata` read-write before `switch_root`. An "install"
mode in `initrd/init` could do the rest without any Android tool:

1. The boot script runs `fastboot boot` with an install image (same kernel, `holo-mode` =
   `install`).
2. `init` mounts `userdata`, creates `/data/steamos` (a new top-level directory, so it is not
   file-based-encrypted, like the one created by hand), and serves a small receiver on the
   USB network (busybox `nc` or `httpd`).
3. The PC script sends `holo.img.xz` (busybox has `unxz`, not zstd). `init` decompresses it in place, checks its SHA-256,
   syncs, and reboots into the normal boot image.

This writes one file into the data partition and nothing else. A factory reset still
removes it.
