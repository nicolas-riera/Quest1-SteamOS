# Power LED (q1-led)

## 2026-12-04: the daemon and its effects

**The LED.** The Quest 1's power LED is the PMI8998's RGB LED: `/sys/class/leds/{red,green,blue}/brightness`, 0..255
per channel. Meta's light HAL scales each channel by 70/255 (0.2745), so that is our default top. The kernel's
charging triggers are set to `none` so that nothing fights the daemon.

**The daemon.** `q1-led daemon` (`src/q1led/q1led.c`, `quest1-led.service`, installed by `device/holo-battery.sh`,
built by `tools/build-native.sh` into `/usr/local/sbin/q1-led`) owns the LED. It replaces what `q1-battery` did for the
LED (q1-battery now only writes `/run/vpower` for Steam). Config: `/etc/quest1/led.conf`, `key=value` lines. The
daemon follows a change within 0.25 s.

- `q1-led set key=value...` edits the file (atomic rewrite); `q1-led get` prints it; `q1-led list` lists the effects.
- Default (`effect=battery`): the stock Quest 1: red under 10 % (charging too since 2026-12-16: three stages while
  charging, red, orange, green), orange charging, green full (or 98 %), white on battery, off in standby unless
  charging.
- Always above the effect (unless `alerts=0` / `standby=effect`): the low-battery red, and standby (`/run/quest1-standby`).

**Keys.** `override` (0: the battery colours, the effect is kept for later; without the key it is on only for an effect other than
`battery`, so a fresh install shows it off: it said on until 2026-12-23); `effect`; `color` / `colors` (one key: names or `RRGGBB`, comma-separated, up to 8); `speed` (multiplier,
default 1); `brightness` (0..1, default 0.2745); `floor` (lowest level of the fading effects, 0..1); `alerts` (1);
`standby` (`battery` | `off` | `effect`); `source` (`gpu` | `cpu`, for `load`).

**Effects** (those of RGB tools such as OpenRGB that make sense for one LED): `battery`, `off`, `static`,
`breathing` (4 s a breath), `breathing_spectrum`, `spectrum` (alias `rainbow`, 10 s a turn), `strobe` (10 flashes a
second), `blink` (0.5 s each), `heartbeat` (72 a minute), `gradient` (3 s a colour), `jump` (1 s), `swap` (each colour
fades in and out), `random` (2 s), `candle`, `fire`, `twinkle` (colors: base, sparkle), `police`, `lightning`,
`sunrise` (2 min a cycle), `battery_gauge` (red to green), `load` (green to red), `temperature` (blue 35 C to red
80 C), `audio`.

**Audio.** The level of what the headset plays: the daemon starts `pw-record` on the default sink's monitor (8 kHz
mono, only the RMS is kept, nothing is stored) as the PipeWire session's user (`steamos`, no supplementary groups),
and kills it when the effect changes or the daemon stops.

**Cost** (measured 2026-12-04, share of one core): static 0.1 %, spectrum 0.4 %, fire 0.3 %, audio 0.4 %. The LED is
written only when a channel changes, 50 times a second at most; a static effect sleeps (config checked every 0.25 s,
battery every 1 s).

**Checked on the headset** without looking at it: every effect sampled from the sysfs brightness files every 50 ms
(periods, fades, floor, speed, brightness, colour lists, `jump` steps, `strobe` 10 flashes in 1 s, `police` sequence,
`battery_gauge` 68 % = hue 0.23, `load`/`temperature` follow the sensors). A static effect makes no write. `audio`
runs as `steamos`, reads silence as 0, and leaves no process or zombie after the change.
Not checked: `audio` with real sound (the user must be asked before any sound is played), standby and the
low-battery override on the device (read in the code only), the looks of each effect.

**Change it.** `q1-led set effect=breathing color=00a0ff speed=0.5`, back to default `q1-led set effect=battery`.
No UI yet. Lasting settings: edit `/etc/quest1/led.conf` (lost at image build unless scripted in `device/`).

## 2026-12-04 (later): `override`, and the tab in the quick menu

- New key `override` (0/1, 1 when absent, so an old config behaves as before). `override=0`: the battery effect shows,
  at the stock brightness, whatever `effect`, `colors`, `speed`... hold: the user's choice is kept for the next time.
  `q1-led get` prints it. Built on the headset (`cc -std=gnu11 -O2 -Wall -Wextra ... -lm`), installed atomically (the
  old binary is `/usr/local/sbin/q1-led.old-pre-override`), `quest1-led` restarted through `q1restart.sh`.
  Sampled from `/sys/class/leds/*/brightness` every 250 ms: no key: 70,19,0 (orange, charging); `override=0 effect=static
  color=0000ff`: 70,19,0; `override=1`: 0,0,70 (blue); `effect=breathing color=00ff00 speed=2`: green 0..67 fading
  with a ~2 s period; `override=0`: 70,19,0 again. The LED was left with `override=0`, `effect=battery`.
- The tab "Oculus Quest" of the quick menu in VR (docs/steam-quick-menu.md) has "Override Power LED" (a toggle), then, when
  on, the effect and the settings that effect has (colours as presets, speed, dimmest level, brightness, load source).
  Which settings an effect shows comes from `q1-led list` (its "(color)" / "(colors)" / "source=" hints) and a short
  table in `src/q1qam/q1qamd` (speed: all but battery, off, static and the sensor effects; dimmest level: breathing,
  breathing_spectrum, blink, heartbeat; colour counts of the multi-colour effects).
- Write access: q1qamd runs as `steamos`; `q1-led set` needs root. `device/holo-qam.sh` writes
  `/etc/sudoers.d/q1qam` (approved by the user, 2026-12-04), checked with `visudo -cf`:
  `steamos ALL=(root) NOPASSWD: /usr/local/sbin/q1-led set *` and nothing else; `q1-led set` itself takes only its
  known keys, one line each (anything else exits 2). q1qamd already parses every value first
  (key whitelist, effect names from `q1-led list`, numbers clamped and re-formatted, `RRGGBB` colours, `gpu|cpu`) and
  runs `sudo -n q1-led set k=v ...` as an argument list, no shell (tested by posting `{"effect":"x;rm"}`: refused).
  Checked on the headset: `sudo -n q1-led set override=0` as steamos works, `sudo -n id` asks for a password,
  `q1-led set bogus=1` is refused.

## Worn 2026-12-15: the dot's colour

With the LED white, the quick menu's "Power LED now" dot showed a light green (user). `led_display()` gave each
channel its own gain (`LED_GAIN` = 1.0, 2.5, 1.0), fitted on the charging orange only. With the same drive on all
three channels, green came out strongest (issue #88).

Calibrated by eye the same day. `q1-led set override=1 effect=static brightness=0.2745` showed ten colours one at a
time, at Meta's level (brightest channel 70 of 255), and the user named each:

| Drive (R, G, B) | Seen as | Dot |
| --- | --- | --- |
| 70, 0, 0 / 0, 70, 0 / 0, 0, 70 | pure red / green / blue | ff0000 / 00ff00 / 0000ff |
| 70, 10, 0 | orange | ff5000 |
| 70, 18, 0 | a lighter, yellowish orange | ff9a00 |
| 70, 35, 0 | yellow-green | d4ff00 |
| 70, 70, 0 | yellow-green, more green | 9cff00 |
| 0, 70, 70 | light blue, almost cyan | 00c8ff |
| 70, 0, 70 | violet | a000ff |
| 70, 70, 70 | white, very slightly blue | eef2ff |

No gain per channel fits these. At equal drive, green reads 2-3 times red and blue a little more than both, yet the
three together still look white. A small share of green also counts for less than that gain (70, 10, 0 is a plain
orange). So `led_display()` now takes the drive relative to its brightest channel and interpolates the dot between
these ten points: inverse distance cubed, exact at each point (`LED_SEEN` in `src/q1qam/q1qamd`). The charging
orange (70, 19, 0) shows as ff9a00 (checked on the headset, read from sysfs) and white as eef2ff.

Colours that mix all three channels (pink, warm white) were not measured and are only interpolated. The user's LED
settings were put back as they were after the calibration.

## 2026-12-15: the LED during an install

The installer's micro Linux has no q1-led and its panels are off for the whole install (`installer/micro-init`), so
nothing on the headset showed that the image was being built. `installer/agent.py` now drives the LED itself while
its `build` job runs: the charging triggers set to `none`, then white and purple in turn every 0.5 s, at the same top
(70/255) as q1-led's default; at the job's end it stays green if the build worked, red if it failed. Only the build
job does this (not the downloads of `prepare`), and an agent without the LED's sysfs files (development on a PC)
skips the writes. Checked off the headset only: the agent's job run against fake sysfs files (blinks seen during a
1.3 s job, green after exit 0, red after exit 3, triggers set to `none`, `prepare` left the LED alone). Not checked:
the LED's driver in the installer's kernel and the colours on the headset.

## 2026-12-23: white fade while the headset restarts or shuts down

**What.** From the moment a shutdown or a restart is asked for, the LED fades white, 1.6 s a cycle at the stock
brightness, until the power goes (the user). `override`, the effect and the brightness of `led.conf` do not change it, and
it works with `quest1-led.service` disabled. Sleep and standby do not start it. **Not yet run on the headset.**

**Why.** The daemon turned the LED off when systemd stopped it, early in the shutdown: nothing showed that the headset was
still busy.

**How** (`q1-led bye`, `quest1-led-bye.service`, `device/holo-battery.sh`):

- Wanted by `poweroff`, `reboot` and `halt.target`, with `DefaultDependencies=no`: it starts with the first stop jobs,
  not when the target is reached, and adds no wait. `Conflicts=` and `After=quest1-led.service`: the daemon has stopped,
  and written its last value, before the fade starts.
- No shutdown stops the unit (no `Conflicts=shutdown.target`).
- systemd's last step (`systemd-shutdown`) kills every process left, except root's whose command line begins with `@`:
  `ExecStart=@/usr/local/sbin/q1-led @q1-led bye`.
- That step then remounts `/` read-only, or moves to `/run/initramfs`: the program locks its memory (`mlockall`), holds
  no file of `/` open for writing (only the three LED files, in sysfs), and needs nothing more from the disk.
- A shutdown with a charger plugged in ends in `q1charger`, whose LED shows the charge: the exitrd
  (`device/q1-charge-poweroff.sh`) holds the fade with `SIGSTOP` (PID in `/run/q1-led-bye.pid`) while it runs, and lets
  it go on if the charger gives up.
- Once a second it writes `q1-led: bye N s` to the kernel log, unless `quest1-log off`: after a restart, pstore holds
  the last lines.

**Not covered.** `systemctl poweroff --force` and `reboot -f` start no unit. The hardware decides what the LED shows
once the kernel cuts the power or resets; after a reset the bootloader lights it until our system's daemon runs.

**Checked.** Off the headset only: the fade's curve (`test_q1led_conf.c`), and `tests/test_led_bye.py` (the unit, the
program against fake LED files, the exitrd holding it). `systemd-analyze verify` accepts the unit. On the headset, a restart
with the cable in: the owner saw it fade until the PC lost the USB device; in pstore systemd-shutdown leaves it out of its last kill,
still remounts `/` read-only, and `reboot: Restarting system` follows 0.08 s after that; no journal recovery at the next start.
Pending: a power off, unplugged and plugged.


## 2026-12-24: white and blue with the boot animation

**What.** While the boot animation plays, the LED does a short animation of its own, then goes back to what it shows
otherwise: the battery colours, or the user's effect (the user). **Not yet run on the headset.**

| Time in the movie | Movie | LED |
| --- | --- | --- |
| 0 to 0.8 s | the logo, erased into the ball (click) | fades in from the state before, a soft white breath |
| 0.8 to 2.2 s | the ball and the turning cube | white crossfades to blue, a little dimmer |
| 2.3 to 2.8 s | the Steam logo forms (loudest sound) | one blue pulse, at its top at 2.8 s |
| 2.8 to 3.6 s | the blue arcs | the pulse relaxes |
| 3.6 to 4.95 s | the Steam logo alone, the sound fading | eases into the normal state |

(The movie's own logo is blue, not white: the white opening is the LED's design.)

**How.** `q1splash` writes `/run/quest1-boot-anim` (the CLOCK_MONOTONIC time of the first animated frame) and removes it
when playback ends. The `q1-led` daemon draws the animation over its normal output (`boot_color`, `boot_mix`,
`boot_step` in `src/q1led/q1led.c`): no new process. Colours are mixed as the eye sees them (gamma 2.2) and never go
under 0.6 of the top, where the LED's 70 steps would start to show. Never brighter than stock, nor than the user's own
brightness. Updated every 25 ms, written only when a channel changes (under 600 writes in all).

- Joins late (daemon or movie): fades in over 0.35 s, ends with the movie.
- Movie stopped early, or standby comes: back to normal in 0.4 s.
- `q1splash` killed: the animation ends 4.95 s after the first frame whatever the file says.
- None at all: standby, battery under 10 %, override on with `effect=off`, brightness 0 or black colours. Charger mode
  runs no `q1splash` nor `q1-led` daemon. SteamVR restarts and wakes don't run `q1splash`.

**Try it** on a running headset, as root: `q1-led bootanim` (the LED only, no movie).

**Cost.** The daemon looks for the file every 50 ms during the first 3 minutes of a boot (every 250 ms after, as
before). `quest1-led.service` runs at nice 5, under the movie's real-time priority.

**Checked.** Off the headset only: `test_q1led_conf.c` (start and end states, steps, crossfade, duration, hand-over
rules) and `tests/test_led_boot.py` (the daemon against fake LED files). Not checked: how it looks, the PWM's real
resolution at low values, what a sysfs write costs, the movie's late frames with it running.
