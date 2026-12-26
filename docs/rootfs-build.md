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

2026-12-20: a headset flashed from a built image could not join a WPA2/WPA3 transition network. NetworkManager gives
wpa_supplicant `key_mgmt` "WPA-PSK FT-PSK WPA-PSK-SHA256 SAE FT-SAE" for it. Tried one set at a time on an access point
that advertises `[WPA2-PSK+SAE-CCMP]`: "WPA-PSK", "WPA-PSK FT-PSK" and "WPA-PSK WPA-PSK-SHA256" joined in under 2 s, while
any set with SAE next to WPA-PSK did not (12 s later still SCANNING or DISCONNECTED, with "Association request to the
driver failed" in the log, NM: "Wi-Fi network could not be found"); `ieee80211w` 0, 1 and 3 made no difference. So SAE is
the trigger, not FT or SHA256. `q1-wifikeys` (installed by `device/holo-wifi.sh`, `tests/test_wifi_keys.py`) takes SAE and
FT-SAE out of a network that also has WPA-PSK and selects it again. A network without WPA-PSK (WPA3 only) is not touched.
It waits on one long-lived `wpa_cli` for the driver-failure, temp-disabled and network-added events, so it does nothing
once the network is joined (an earlier version polled every second). Checked on a running headset (joined, address,
internet), not on a freshly flashed image, and only against one access point model. The cause, and WPA3 itself: next section.

## Wi-Fi: WPA3 (2026-12-25, issue #178)

On somebody else's headset, "WPA2" joined, "WPA2/WPA3" and "WPA3" did not, though Meta's own system had joined WPA3 with it.
In their report, wpa_supplicant says "Association request to the driver failed" 0.05 to 0.3 ms after each "Trying to
associate", and the Wi-Fi driver logs nothing: the request never reached it.

**Cause: cfg80211 refuses the "WPA version".** wpa_supplicant 2.11 asks for WPA3 as `NL80211_WPA_VERSION_3` when the
kernel is recent enough to know it, which it reads from nl80211's highest attribute: `NL80211_ATTR_SAE_PASSWORD` (277)
or more. Meta's 4.4 tree stops at 261 (external authentication), but for one attribute added with upstream's number,
284 (`NL80211_ATTR_IFTYPE_AKM_SUITES`): it passes for a newer kernel, gets version 3, knows the bits of 1 and 2 only
and answers -EINVAL. That is any SAE request, so also what was measured on 2026-12-20 above and put down to the
driver. The rest of what WPA3 needs is there, with upstream's numbers: the driver is built with SAE, leaves it to the
supplicant (`NL80211_CMD_EXTERNAL_AUTH`), lists its key managements and says so in its features (`iw phy`: "Device
supports SAE with AUTHENTICATE command").

**"WPA2/WPA3" failed too** because Steam makes a profile with `key-mgmt=sae` alone as soon as the access point has SAE and
CCMP, WPA2 beside it or not (read in its client of 2026-11-01; the current one has the same strings). NetworkManager then
gives "SAE FT-SAE", and `q1-wifikeys`, which only takes SAE away beside WPA-PSK, has nothing to do.

**Fix**: `kernel/wifi-wpa3-version.patch` takes version 3 as version 2, which with the SAE key management is how the driver knows
WPA3, and how older supplicants ask for it (`tests/test_wifi_wpa3.py`). Accepting the bit as it is would not do: the driver
looks for version 2 when it joins again with a cached key. `q1-wifikeys` stays, for the profiles that have both (`wpa-psk`, not
Steam's): protected management frames are then optional, wpa_supplicant leaves that choice to a driver that picks the access
point itself, and this one takes "not required" for "none" (`mfp 0` below), which WPA3 does not allow. They stay on WPA2.

**Measured in QEMU**, with the headset's kernel (`tools/build-boot.sh vm`, plus cfg80211), the headset's own `wpa_supplicant` 2.11, and
a made-up driver that talks to cfg80211 as Qualcomm's does, its access point's side of SAE being hostap's `sae.c`:

| Profile | Access point | Kernel before | With the patch |
| --- | --- | --- | --- |
| SAE (Steam) | WPA3 | -EINVAL | SAE done, same key (PMKID) on both sides, associated, PMF required |
| SAE (Steam) | WPA2/WPA3 | -EINVAL | the same |
| WPA-PSK and SAE | WPA2/WPA3 | -EINVAL | SAE done, associated, but `mfp 0` |
| the same after `q1-wifikeys` | WPA2/WPA3 | WPA2, associated | the same |
| WPA-PSK | WPA2 | associated | the same |

**On the headset, against a real access point** (2026-12-25, 5 GHz, one router model, its setting changed between the runs; the kernel of
before, with `shim`: `wpa_supplicant` asks as the patch makes of it, and what comes after is the real driver and firmware):

| The router's setting | Without | With | Protected management frames |
| --- | --- | --- | --- |
| WPA2/WPA3, Steam's profile (`sae`) | not tried | WPA3, an address, internet | 1 (optional) |
| WPA2/WPA3, the profile from when it was WPA2 (`wpa-psk`) | "Association request to the driver failed", 3 times in 4 s | WPA3, an address, internet | 1 |
| WPA3 | the same refusal | WPA3, an address, internet | 2 (required) |

So a headset that was on a WPA2 network lost it too when the router went to WPA2/WPA3, until `q1-wifikeys` took SAE out of the profile: from then on WPA2 again.
**Since later that day a profile saved for WPA2 joins a WPA2/WPA3 network with WPA2**, without protected management frames: with "optional" ones the stream was
unusable (docs/streaming.md, "Wi-Fi alone"). One saved for WPA3 stays WPA3. `q1-wifikeys` no longer takes SAE out of wpa_supplicant's network.
A new connection right after a cut one is refused once (status 30, "try again later": the access point still protects the old one) and passes 2 to 10 s later.

**Not checked**: the patched kernel itself on the headset; roaming between access points; WPA3 that only allows hash-to-element (6 GHz, which this chip does not
have). `tools/headset-dev/wpa3-try.sh` joins such a network for some seconds and comes back, on a kernel without the patch too (`shim`). Have the headset on USB:
where the network only has WPA3, such a kernel does not come back by itself.

**A network that came back and refused** (2026-12-26, a tester's logs, WPA3 by the driver's "F4" line). Joined 2 s after the start; 90 s later the access point sent
everybody away and was gone for 17 s; then each of 110 associations in 5 minutes was refused with status 1, "unspecified failure". What
the driver's source says of it:

- once joined with WPA3, the driver keeps the key and skips the password exchange the next time (open authentication, with the key's
  name). An access point that restarted does not know that name. The driver forgets the key on status 53 only, "invalid PMKID";
- it left wpa_supplicant's RSN Extension element (244, hex F4) out of the association request, while the handshake after it repeats
  that element and an access point may compare both.

`kernel/wifi-wpa3-reconnect.patch`: any refusal while a key is saved drops it and tries once more with the password; the element is sent.
**Not proven to be his fault's cause**: a refused association looks the same either way in those logs, and his access point is not here.

## The clock (2026-12-20)

The Quest has no battery-backed clock: the RTC reads 1972, and nothing set the date after boot. On a headset flashed from
a built image it was months off, Steam's TLS connections to its servers failed, and its sign-in did nothing (the
connection log showed "websocket failures" while plain HTTP worked). `device/firstboot.sh` gave `systemd-timesyncd` the
`aid_inet` group it needs for its NTP socket but never enabled the unit; it does now (`tests/test_timesync.py`). Checked by
enabling it on a running headset: "System clock synchronized: yes", and Steam connected within a minute. Not checked on a
freshly flashed image.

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
`/etc/quest1/log.conf`, on by default). Off: the 15 loudest services we start (every one since 2026-12-23, below: fakelogd, Monado,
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
- The install: on for every install (the user, 2026-12-23; until then off for the normal one). `--logs off`
  (`installer/update.py fresh`, `remote.py install`) writes `log=off` to `/etc/quest1/log.conf` before the install
  scripts run (`holo-logs.sh` keeps a setting already there); the app's install sends on
  (`app/src/engine/work.rs`). An update keeps the headset's setting, so a system installed with off stays off.
- The page: a "Logs" toggle. The driver shows the system's setting there, read again at each settings poll (twice a
  second), so `quest1-log` on the command line shows on the page too; a change on the page goes to `/tmp/quest1-logs`
  (user steamos), which `q1-log.path` hands to `quest1-log follow` (root: only "on" or "off" is taken).
  Checked on the headset, with the driver built there: the page showed on, as the setting; `quest1-log off`: the page
  off within the poll (SteamVR then drops the key from `steamvr.vrsettings`, off being the default); "on" written to
  `/tmp/quest1-logs` as steamos: the setting on, its 15 drop-ins removed, the page on again. A click on the page
  itself is still to be checked worn.

### What the switch missed (2026-12-23)

Every place our code writes a log was listed from the source and compared with the headset after 6 hours of a boot.

- **60 services were not switched**: `q1-log.py` named the 15 loudest of one boot. `android-sensors-hal` wrote 39 300
  journal lines in 6 hours, more than any other (fakelogd 29 700, Monado 20 300), and went on with the logs off.
  `UNITS` now names every service the install writes or overrides, and `EXEMPT` the two left out, with why
  (android-ovrstub, q1screencast, a user unit). `tests/test_log_switch.py` reads the install scripts and fails when a
  new service is in neither.
- **Core dumps** (`q1-core`): written whatever the setting, though they hold a process's memory. None with the logs
  off; the restart of Steam on broken shared memory stays.
- **The ADSP crash log** (`/var/log/quest1-adsp.log`): not written with the logs off.

Still written with the logs off, on purpose: the map events (q1anchord reads them), the sleep log, android-ovrstub's
output. Still not switched: the daemons of the modem stage (`/run/android-modem`, all empty on the headset), Steam's and SteamVR's own
logs and minidumps (Valve's). (The stream's stall records follow the switch since then.)

The journal holds personal data when the logs are on (MAC addresses, the Wi-Fi network's name, serial numbers, Steam
IDs, from the system, Meta's services and Steam): anything that sends logs off the headset has to strip them.

Checked by the unit tests only, not yet on a headset: the drop-ins take effect at the next boot after an install.

### What the switch missed, again (2026-12-25)

The owner asked whether everything we log follows the switch. The same comparison, from the source:

- **The kernel's log.** A service's `LogLevelMax=` does not reach what it writes to `/dev/kmsg`. `q1-hangwatch` (a line a minute, more when something
  hangs) and `q1-memguard` went on there, and from there into the journal. With the logs off q1-hangwatch, which does nothing else, is not started
  (a condition in its drop-in, so ~1 % of a CPU less), q1-memguard writes to its stderr, which the drop-in holds back, and `q1-core` leaves no line.
- **What `systemd-run` starts** has no unit file, so the list did not have it: the work after a sleep (`quest1-sleep-wake-<time>`) and the tracking started
  again for the hands (`q1-hands-repair`). A drop-in for a name that ends with "-" serves every unit that begins so, those made on the fly included
  (tried with systemd 257: the line of one such unit missing from the journal, that of another name there). The charger's sound is started so
  too, without a name, and writes nothing.
- **Encore's own log** (`encore-cli.log`): written by each question to Meta's store and deleted at the end of a game only. Not written now. The
  engine's log of a game is still written while the game runs, since it says why one stopped, and deleted as it ends.

`tests/test_log_switch.py` now also fails for a new writer to `/dev/kmsg` that does not know the switch, and for a new named `systemd-run` unit.
On purpose still written: what comes before the system is there (`initrd/init`) or after it (the charge with the headset off), a few lines in RAM.
Unit tests only: a boot with the logs off is still to be looked at on the headset.

### What the logs cost, now on for everybody (2026-12-23)

Read on the headset, 6.4 hours after a boot (load ~10, the development headset in use):

- **Flash**: the journal is in RAM and writes nothing. What logs write to storage: a core dump at a crash (5 to 16 MB),
  a stall record at a stream stall (57 KB at most), the ADSP log at its crashes. The map and sleep logs are written
  whatever the setting (the map log ~190 KB an hour, from its two files and their dates).
- **Caps**, all added up: on storage, map 8 MB, sleep 64 KB, ADSP 128 KB, stall records 40 files (~2.3 MB), core dumps
  **256 MB** (new: there were 4 files of any size), so about 267 MB, of which our cores are nearly all. Steam's own logs
  (174 MB here) are Valve's and are written either way. In RAM: the journal 64 MB, the layer 2 MB a program (~25 MB with
  the 13 seen).
- **CPU**: journald 122 s in 22 900 s (0.5 % of one core), fakelogd 45 s (0.2 %), 574 journal lines a minute.
- **Noise cut**: `q1wmrhal` wrote 39 315 lines (2 MB, all the sensors HAL's output), one for each exposure the HAL asked
  for: now one when ours takes over or leaves. fakelogd wrote 29 600 lines, 257 different ones once the numbers are
  taken out: a line that only differs by its numbers is now written once in 10 minutes, with the count. Left: Monado's
  three statistics lines every 4 s (15 400 lines, 4.7 MB, the most bytes) and q1handsd's (6 400 lines).

`q1pairing` no longer logs the controller's serial.

### `quest1-log report` (2026-12-23)

One archive to send for help: `quest1-log report` writes `/tmp/quest1-report-*.tar.gz` (root's only) and prints its
name; `quest1-log report -` writes it to the output (the PC app, over ssh). This boot's journal and kernel log, the
layer's and SteamVR's logs, the map, sleep and ADSP logs, the last stall records, pstore, the names of the core dumps,
the system's state. Never a core, a minidump, Steam's log folder, vrlink's log, a configuration file, a snapshot or a
recording. 8 MB of text at most, 90 s at most, each part may fail alone (`notes.txt` says which).

Personal data goes out three ways: the values the headset knows (host, Wi-Fi, account and device names, serial,
addresses, read only for that) replaced literally; patterns (MAC and IP addresses, e-mail addresses, Steam IDs, UUIDs,
serials, long hex and token strings, positions); whole lines dropped (vrlink's connection id, passwords and tokens, the
hands' poses) and whole units (sshd, NetworkManager, wpa_supplicant and others; of Steam's output only our lines and
failures). A name that is in none of the files read and follows no pattern, as a neighbour's network in a driver's
line, can still pass: the person sending it can open it first. `tests/test_log_report.py`.

Run on the headset from a temporary folder (nothing installed, 9 hours after a boot): 16 s, 400 KB of archive for 6 MB
of text. None of the 28 values the headset knows, nor of 13 taken from other places (NetworkManager, BlueZ, Steam's
connection log), nor an address, a Steam ID, the serial or a position was in it (the only dotted numbers are Chrome's
version). The journal part (4 MB) went back 55 minutes there, fakelogd's repeats still in it.

The boot before is in it only through what is on disk (map, sleep, ADSP, stall records, core names, pstore). Its
journal would need `Storage=persistent`: the whole journal written to flash, at least the 10 MB per 6 hours it grew by
here, against none now. Not done.

## The storage's free blocks (2026-12-23)

Android tells the flash which blocks are free (`fstrim`) while a headset charges; SteamOS never did (`fstrim.timer` is off in Holo), so
the storage kept copying around what games and old versions had left, and writing gets slower over the months. `q1-trim`
(`device/q1-trim.sh`, set up by `holo-perf.sh`) does it every 3 days, only while nobody wears the headset (`/tmp/quest1-unworn`), one GB
at a time; put on in the middle, it goes on later. Measured on the 64 GB model, 33 of 52 GB in use: 3.7 s for all of it, 50 ms for most
GBs, 405 ms for the longest. Not `fstrim.timer`: it is due once a week at midnight, and what it missed asleep it does right after the
start, when the headset is put on.

## What is left out of Holo's packages (2026-12-24)

[`installer/slim.txt`](../installer/slim.txt) holds pacman's `NoExtract` patterns: the files are not unpacked at an install, a
version made by an update drops them (it shares the rest with the version in use by hard links, which keeps its own), and
`holo-update.sh` puts the same patterns in `/etc/pacman.conf` for later package updates. An installed system measured 12.9 GB of
52: swap file 4.1, one version 6.1, Steam in `/home` 2.3. Added on 2026-12-24, from a `du` of that version:

| Left out | MB | Who reads it |
| --- | --- | --- |
| Translations of languages not offered (`/usr/share/locale`) | 224 of 515 | programs and KDE; desktop mode takes Steam's language (`plasma-sync-steam-language.sh`), all of which are kept |
| ibus's emoji names of other languages | 77 of 108 | ibus's emoji picker |
| Qt WebEngine's words of other languages | 20 of 41 | Qt WebEngine, which falls back to English |
| Plasma's emoji names of other languages | 7 of 9 | Plasma's emoji picker, which falls back to English |
| KDE's default wallpaper in portrait and ultrawide | 23 of 39 | Plasma picks the size nearest the screen; 16:9 stays |
| `libQt6QmlDom.a`, `libQt6QmlLS.a` | 42 | only a build of Qt's own QML language tools |

About 390 MB a version. The languages kept are Steam's (the PC app's 29, Arabic, Malay, `nn` and `no`) with their variants, and
English; a `{lang}` line of `slim.txt` stands once for each (`parts.slim_patterns`, the awk in `holo-update.sh`, and
`tests/test_installer_parts.py` holds the two together).

- **During an install or update pacman gets only the 15 patterns without exceptions** (`parts.slim_for_pacman`), and the translations go
  when the version is finished (`Context.drop`, which already went through the whole list). Before its hooks, pacman compares every file it
  installed with every pattern, silently, on one core: the installation stood on "installing samba...", the last package, for 35 s
  with 11 patterns (three installations, 2026-12-23) and for 433 s with the 140 of 2026-12-24 (2026-12-26, seen on the headset: pacman
  at 100 % of a core, no disk activity). About 330 MB are written and deleted again; the room for them was already asked for.
- The room comes back once no version has the files: the version before an update keeps them until the next one removes it.
- A line taken out of `slim.txt` brings nothing back by itself: the package's files return when pacman installs that package
  again (its next version, or a repair, which looks only at what `slim.txt` still allows).

Kept, after a look: the Noto CJK fonts (306 MB: seven weights of Sans and seven of Serif, the same characters but not duplicates;
keeping Sans and Serif Regular and Bold alone would save about 215 MB, a choice of looks), the other Noto fonts, `/usr/share/i18n`
(to generate a locale), headers and the other static libraries (packages are built on the headset), Python's compiled files
(start time), the icon and cursor themes, the SteamOS wallpapers (22 MB, offered in the picker), Qt WebEngine's developer tools
(11 MB), `guile` and `perl` (needed by `make` and `git`).

Not tried on a headset yet: an install or update with these patterns, desktop mode in another language afterwards, and the
emoji pickers.

## Proposed build

(2026-11 notes, superseded: the system is installed by [`installer/update.py`](../installer/README.md) on the headset itself,
and updated by it, [updates.md](updates.md).)

1. **Base image in CI.** GitHub's `ubuntu-24.04-arm` runners are arm64, so the Holo rootfs
   can run in a plain chroot or `systemd-nspawn` without emulation. Unpack
   `system.rootfs.zst` into an ext4 image (`tools/mkholo.sh`), run `native-setup.sh` and
   `firstboot.sh`, install the packages, then build libhybris, Monado, xscreen and
   our libraries inside it. Everything in that image is public.
2. **What cannot be redistributed** (Steam client, SteamVR, gtk2) stays out. The image
   would boot to the 3DoF OpenXR runtime, Wi-Fi and SSH. The user then adds Steam and
   SteamVR from their own copies, with a script in the image.
3. **Size.** The image holds about 2.2 GB of data. Compressed with zstd it should stay under
   GitHub's 2 GiB limit per release file. Splitting it is the fallback.

## Installing it without Android root

(Superseded in the same way.)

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
and the telnet/serial shell are up (so debugging works), MODE=holo only, and runs `charger_mode`, which switches
CPUs 1-7 off, never touches /persist, and runs `initrd/q1charger.c` (static) in a restart loop:
the level on the panels for 10 s (below), power LED from the battery state (colours as `device/holo-battery.sh`: red under 10 %, orange charging,
green full or 98 %+), power key (qpnp_pon, KEY_POWER) held 2 s reboots normally, 10 s unplugged powers off
(cancelled when replugged). Logs to the kernel log.

2026-12-18: Meta's own charger was removed. Measured on the headset 2026-12-17 while it ran: its HIDL calls failed
at every poll (binder transaction failed 29189/-22, ~1950 failures since boot) and its battery screen never drew;
the user wants only our own charger. The bionic property area built for it (`/etc/charger-properties`, the
`tools/mkproparea.py` step of the image build) went with it — the 2026-12-18 line-continuation fix to that step is
moot with the step gone. `mkproparea.py` itself stays for the other device scripts.

`CHARGER_TEST_OUT=<file> bash tools/build-boot.sh image ...` also writes a test image with the mode forced on the
command line (the normal command line is unchanged); `fastboot boot` it with the headset on the PC.

Tests: `tests/test_charger_mode.py` (off the headset: the mode's detection on the command line, that charger mode
runs only q1charger, nothing mounted). Still to check on the headset (issue #29): the test image (LED, panels off,
power key hold, unplug timer), then once SteamOS is flashed the real trigger (powered off, charger plugged in,
`androidboot.mode=charger` in /proc/cmdline) and the current and temperature after 10 minutes in charger mode.
2026-12-17, first check on the headset: the mode detection works, the headset charged (~247 mA, orange LED), but
Meta's charger ran with the failing HIDL calls above — that is what led to the removal.

2026-12-22: `/dev/fb0` appears a few seconds into this boot, after q1charger looked for it once: the panels were not turned
off and the bootloader's picture could stay on them for the whole charge. It now tries for 10 s. Not checked on the headset.

### The level on the panels, and the LED at the unplug (2026-12-23)

Until then the panels stayed off all along, and the LED went red for the ten seconds between the unplug and the power off
(not charging, not full: the colour of a fault). The owner took both for faults.

- **The picture**: SteamOS's status bar, the percentage and the battery, in its own proportions (16 px text, 5 px of space, a
  battery 22 px high in its CSS), 4 of our pixels for one of its (8 was too big worn). Green, pink from 20 % down, a bolt
  while charging, a tick once full. Shown for 10 s at the start, at each press of the power key and when the cable comes
  back, then the panels go off. Each time it is up to 8 pixels away from its last place, alike for both eyes.
- **The font** is SteamOS's, Motiva Sans Medium, a commercial one: not in the repository. The installer downloads it from
  the server of Steam's web pages (`installer/sources.json`, `charger_font`) into `/usr/lib/quest1/charger.ttf`; the
  files of the same name in SteamVR are not plain fonts. `q1charger` reads the eleven glyphs itself. Charger mode copies
  the file to RAM from `userdata`, mounted read-only without replaying its journal and let go at once; the plugged-in
  shutdown takes it along with the program. Without it (an older installation, the development image) `q1charger` draws
  digits of its own: an install or a start never fails for it.
- **The LED** goes off as soon as the cable is out, and so does the picture.

Checked on the headset in charger mode after a real power off (`androidboot.mode=charger`), the program replaced in RAM: the
owner saw the picture and chose its size; 0.65 s to take the panels over, then the fade. Off the headset:
`tests/test_charger_mode.py` (the picture, the font, a broken font, the shift, the LED at the unplug). Not checked there yet:
the font read from `userdata`, the plugged-in shutdown.

### Direct handoff on plugged-in shutdown (2026-12-18)

Powering off on USB used to start the hardware again just to reach charger mode. The wearer saw a
Meta logo, the bootloader notice and the same logo again. The system now finishes shutting SteamOS
down and runs the charger in RAM on the same kernel. A restart, a cold start or plugging in after
poweroff still goes through firmware.

- `tools/build-native.sh` builds a static copy of `initrd/q1charger.c` for the SteamOS root. This path
  works with an existing boot image that supplies `/run/holo-init/busybox`. No boot image update is
  required. `device/holo-battery.sh` installs the script and enables `quest1-charge-poweroff.service`
  only as a dependency of `systemd-poweroff.service`.
- After normal unit teardown, `device/q1-charge-poweroff.sh stage` checks for external power (only;
  2026-12-18: the power-key check was removed, because without external power there is nothing to
  charge and a missing key device must not fall back to firmware, which boots Meta's stuck charger
  screen). Check all supplies because the test PC showed `pc_port/online=1` and `usb/online=0`. If
  the checks fail, a required executable is missing, or another shutdown environment already exists,
  the script leaves shutdown alone. It publishes the [systemd shutdown environment](https://systemd.io/INITRD_INTERFACE/)
  in one rename after both static binaries and the PID 1 script are ready.
- Once systemd has stopped userspace, synced storage and switched into RAM, the script detaches
  `/oldroot`. PID 1 can still be in the CPUs 4–7 cpuset, so both clusters use the powersave governor
  instead of offlining all CPUs except CPU 0. The charger requests panel powerdown directly, avoiding
  an unblank. It rechecks the power key and external supply. A failure or charger exit falls back to
  hardware poweroff. Hold power for two seconds to restart or unplug for ten seconds to turn off.
  This RAM environment starts no network or serial login shell.
- To revert on SteamOS, run `systemctl disable quest1-charge-poweroff.service` as root. The next
  plugged-in shutdown will use the original poweroff path.

Measured on the full userdata installation with systemd 258.2. The unit passed `systemd-analyze verify`.
One `systemctl poweroff` under the restart lock reached the charger in under nine seconds with no kernel
uptime reset. A temporary serial observer confirmed the old root was gone, the charger opened the power
key, panel power read zero and the LED values were 70/19/0. The observer lived only in RAM for that boot.
Across 40 charger samples over 315 seconds the panels stayed off, battery temperature was 23–24 °C
and charge rose from 40% to 41% (344 mA mean from the change in charge counter). The previous kernel
log showed a 160 ms press and release, then a 2.004 s hold that triggered the expected restart.
SteamOS came back with the service enabled and the temporary observer gone. That key press ended the
planned ten-minute sample. Unplug, wall power, the loop-mounted root and a full cold boot on cable
insertion were not exercised in this test.

## The time zone (2026-12-20)

A headset flashed from a built image had no `/etc/localtime`. Steam passed "Etc/Unknown" to its UI, and the SteamVR
dashboard threw "RangeError: Invalid time zone specified: Etc/Unknown" and never drew its bottom bar: only the Steam
window showed. `device/holo-identity.sh` links `/etc/localtime` to UTC when it is missing
(`tests/test_default_time_zone.py`). It writes no `/etc/timezone`: timedated rewrites `/etc/localtime` only, so a copy
written once would go stale when the user picks a zone. Checked on a running headset with `/etc/localtime` set and
`/etc/timezone` removed: after `systemctl restart steam` and `quest1-frame restart` the dashboard log held no "Invalid
time zone" line and the bar drew. An earlier try that seemed to need `/etc/timezone` did not restart SteamVR, so the
dashboard had not reloaded. Not checked on a freshly flashed image.

**2026-12-26, the zone by its name.** Every service has `TZ=:/etc/localtime` (`device/holo-perf.sh`). Chromium's ICU takes
what follows the colon for the zone's name: measured on the headset, `ucal_getDefaultTimeZone` answered
"/etc/localtime", Steam's pages saw "Etc/Unknown", and clicking an update's patch notes crashed the page
("RangeError: Invalid time zone specified: Etc/Unknown"). With `:Europe/Paris`, `:America/Argentina/Buenos_Aires`,
`:UTC` and `:Etc/GMT+3` it answers the right name. So the `steam-q1` and `steamvr-q1` launchers export `TZ=:<name>`, read
from the `/etc/localtime` link (`tests/test_default_time_zone.py`). TZ stays set: without it a crash handler could hang.
Steam's page itself has not been seen with this change yet.

## The development headset brought to the repository's state (2026-12-21)

Until now the development headset had been changed piece by piece, by hand and by single `device/` scripts; many
contributor changes (the modem split, the boot ordering of `holo-android-blobs`, the new units) had never run on it.
On 2026-12-21 it was brought to exactly what an image built from `main` holds, the way the installer does it:

1. **Binaries:** the `prebuilt` branch's `native-arm64.tar.zst` (CI, built from fc77750) unpacked over the root
   (`tar --keep-directory-symlink`; a backup of the 759 files it replaced kept on `/userdata`), except the four built
   by hand from later commits (q1splash, q1logo, `libq1wmrhal.so`, `q1-ptprovider`). It added `q1charger`,
   `monado-gui` and `/usr/lib/quest1-native.json`.
2. **Everything else:** `device/install-image.sh` run on the live system (not in a chroot, so the scripts' start and
   restart ran for real), from a `git archive` of `main`, after a backup of `/etc`, `/usr/local` and the user's
   `.config`. It ended with "install-image: done"; the only error was `hostname: command not found` (holo-identity.sh,
   fixed since). It rewrote 33 units and 12 programs and added 14 files, among them `android-modem-prep`/`-rpc`/`-wifi`,
   `q1-wifikeys`, `quest1-charge-poweroff`, `quest1-wait-steam` and `q1-wait-dashboard`.
3. **Left from hand work, removed:** two drop-ins from 2026-11-02 that the repository's units already contain
   (`android-ovrstub.service.d/skip-ipcbroker.conf`, `android-trackingservice.service.d/ipcbroker.conf`), the old
   `holo-android-hals-install`, and the bridge drop-in `holo-audio.service.d/zz-audio-ready.conf` (the repository's
   `holo-audio.service` now writes `/run/quest1-audio-ready` itself). The old `hands-v72.conf` in `/etc` is replaced
   by the volatile one `holo-android-tracking` writes at each boot (in `/etc` again since 2026-12-22, docs/performance.md).

Then six boots: no failed unit, Wi-Fi up, `quest1-output` the default sink, Meta's tracking, Monado, SteamVR and Steam
up, the boot animation complete (298 frames, 0 failed commits, 1-3 frames late). One problem seen: Steam exits once
at every boot (issue #156, also before this update). Its source tree passes the host tests (302 in WSL, 184 on
Windows). Not checked: WMR controllers, charger mode (`q1charger`), worn use.

## Setup fixes from building a fresh image and booting it on a Quest 1 (2026-12-21)

Three problems seen on an image built from `main` and RAM-booted with `fastboot boot` (the `/data/steamos/holo.img`
development layout, nothing flashed). Each fix is in a `device/` script or `tools/build-boot.sh`, so a fresh image
gets it.

- **Wi-Fi could not connect from Steam's UI or its first-run setup.** Scanning worked and `nmcli dev wifi connect`
  joined, but Steam's Connect failed and saved no profile. Steam's `logs/client_networkmanager.txt` gave the cause:
  `nm_client_add_connection_async: 802-11-wireless.band: 'no6' is not a valid band`. In Frame mode Steam's Wi-Fi UI
  gives a new profile `band_filter = "no6"` ("Limit Connection to Lower Bands";
  `ON_FRAME && hasNon6GHzChannel ? 'no6' : undefined`), while NetworkManager 1.54.2 (Holo core `mash-20251118.3`)
  only accepts the band `a` and `bg` (`valid_bands` in `nm-setting-wireless.c`): the daemon rejected the connection.
  The Quest 1 has no 6 GHz radio. `q1-steamui-patch` now also wraps `SteamClient.System.Network.Device.Connect` and
  `SetOptions` and drops that one protobuf field when it is "no6" (`tests/test_steamui_patch.py` runs the hook in
  node against both message shapes). Checked on the headset: the daemon accepted a `band no6` profile and activated
  it only with NetworkManager built with `"no6"` in `valid_bands` (a patched 1.54.2 did; unpatched 1.54.2 refused
  it), and a profile without the field connected and autoconnected. Not checked: Steam's Connect clicked after the
  JS patch, and the first-run setup's Wi-Fi page before the patch has been injected (the service starts beside
  Steam and re-applies when the context reloads).
- **No SSH in a freshly built image.** `device/native-setup.sh` (the setup step, before `pkgs` installs openssh) ran
  `systemctl enable sshd.service 2>/dev/null || echo "sshd not installed (yet)"`: the unit did not exist yet, so the
  enable was skipped and nothing showed. `device/install-image.sh` (the native step, after `pkgs`) enables
  `sshd.service` now (`tests/test_boot_units.py`). Checked on the headset after `systemctl enable sshd`: sshd started
  at the next boot and accepted the PC's key.
- **The installer image could not build an image on the headset.** `tools/build-boot.sh` did not copy
  `installer/frame_ota.py` into `installer.img`; `agent.py` imports `build_image`, which imports it, so the agent
  crash-looped with `ModuleNotFoundError: frame_ota`. Added to the copy list; `tests/test_boot_units.py` now checks
  every local module the agent's imports need is in the image. Worked around on the headset by writing the file
  into `/installer` over the rescue telnet; the rebuilt-installer boot was not repeated after the fix.

A full image build with these three changes was not run.
