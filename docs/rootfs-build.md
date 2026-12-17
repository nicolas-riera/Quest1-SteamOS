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

## Charger mode (charging while off)

With the headset off and a charger plugged in, the bootloader starts the boot image with `androidboot.mode=charger`
on the kernel command line (Meta's OS then only shows its battery screen). The PMIC charges on its own (kernel
drivers), so SteamOS must not start. `initrd/init` looks for ` androidboot.mode=charger ` right after the USB gadget
and the telnet/serial shell are up (so debugging works), MODE=holo only, and runs `charger_mode`, which never
switch_roots, mounts userdata read-only at most and never touches /persist. It switches CPUs 1-7 off like Meta's
init does, then:

1. Phase 2, Meta's own charger: the system tree is read-only, from userdata `/usr/lib/quest1/meta/system` (full
   install) or the `system_a` partition (dual boot). In RAM: `/system`, `/apex/com.android.runtime`, `/res`,
   `/dev/graphics/fb0`, a bionic property area built at image time by `tools/mkproparea.py` (`/etc/charger-properties`,
   our own few `ro.*` values), `hwservicemanager`, then `/system/bin/charger` (battery screen, power key hold reboots,
   10 s after an unplug it powers off). Started up to 3 times.
2. Phase 1, fallback (`initrd/q1charger.c`, static): panels off, power LED from the battery state (colours as
   `device/holo-battery.sh`: red under 10 %, orange charging, green full or 98 %+), power key (qpnp_pon, KEY_POWER)
   held 2 s reboots normally, 10 s unplugged powers off (cancelled when replugged). Logs to the kernel log.

`CHARGER_TEST_OUT=<file> bash tools/build-boot.sh image ...` also writes a test image with the mode forced on the
command line (the normal command line is unchanged); `fastboot boot` it with the headset on the PC.

Tests: `tests/test_charger_mode.py` (off the headset: the mode's detection on the command line, the property area,
nothing mounted writable). Still to check on the headset (issue #29): the test image's phase 1 (LED, panels off, power
key hold, unplug timer) and phase 2 (Meta's charger starts, its animation on both panels, rotation); then, once
SteamOS is flashed, the real trigger (powered off, charger plugged in, `androidboot.mode=charger` in /proc/cmdline)
and the current and temperature after 10 minutes in charger mode. 2026-12-18, with the branch rebased on main: the image step's
`mkproparea.py` line had literal `\n` where its line breaks should be; bash passed a stray `n`, which `mkproparea.py`
skipped as a missing property file, so the area was right, but the line is now split as meant.
