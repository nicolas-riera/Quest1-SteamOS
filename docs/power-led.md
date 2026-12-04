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
- Default (`effect=battery`): the stock Quest 1: red under 10 % on battery, orange charging, green full (or 98 %),
  white on battery, off in standby unless charging.
- Always above the effect (unless `alerts=0` / `standby=effect`): the low-battery red, and standby (`/run/quest1-standby`).

**Keys.** `effect`; `color` / `colors` (one key: names or `RRGGBB`, comma-separated, up to 8); `speed` (multiplier,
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
