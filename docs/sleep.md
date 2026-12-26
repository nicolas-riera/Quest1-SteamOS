# Sleep (suspend to RAM)

Goal (user, 2026-12-15): put the headset to sleep, leave it for hours, lose little battery, and wake it with the power
button with everything working. Steam's Sleep (power button short press, the dashboard's power menu) already ran
`quest1-standby`, an *awake* standby: panels off, Meta's tracking asleep, the kernel running. The kernel suspend
(`/etc/quest1-sleep` = `deep`) was opt-in because of four faults found 2026-11-03. Since 2026-12-16 it is the default
("The session now"), checked on the headset ("Checked on the headset, and what is left").

## 2026-12-15: why the first attempt failed, read from Meta's kernel sources

Sources: facebookincubator/oculus-linux-kernel at the commit `tools/build-boot.sh` builds
(`drivers/staging/oculus/mcu/syncboss/syncboss_spi.c`, `sound/soc/codecs/cm710x.c`, `drivers/platform/oculus/vs1-board.c`).
Written before any run on the headset; what the runs found after is in the dated sections below.

| Fault seen 2026-11-03 | Cause in the sources | What is done |
| --- | --- | --- |
| Tracking lost, head spinning | `syncboss_suspend()` stops the SPI stream when `streaming_client_count > 0` and `syncboss_resume()` starts it again under the same clients (`do_syncboss_resume_work`). The sensors HAL and trackingservice keep their file descriptors and read a stream that restarted (new MCU boot, sequence and timestamps reset). Android's power manager closes those clients before it suspends. | `quest1-standby` stops Meta's stack (`holo-android-tracking sleep`) before the first suspend and starts it again after the wake (`holo-android-tracking wake`, the same sequence as `restart`: ~15 s). With no client the driver does nothing at suspend and the MCU is already asleep (the last close sends it its shutdown message and waits for it). |
| Proximity wakes the headset while worn | The MCU's wakeup GPIO is a wake irq (`irq_set_irq_wake`, line ~2284) and the prox wake is enabled whenever a `/dev/syncboss_powerstate0` handle is open (`powerstate_client_count`, `push_prox_cal_and_enable_wake`). The old session suspended with the HAL (and Monado) holding it, and `eat_prox_on_events` only hides PROX_ON from clients, it does not stop the wake. | The HAL is closed (above). **Monado still holds the powerstate handle** (`prox_fd`, `comp_window_mdp.c`): the MCU's prox wake can still fire. Handled as a spurious wakeup: classified by its irq, suspended again at once, counted in the log. Since PR #99 Monado closes its handle while `/run/quest1-standby` exists, and quest1-standby holds one only for the put-on wake (its setting). |
| No sound | The CM7104 codec's suspend powers its regulators off and resets its DSP (`cm710x_codec_suspend`); the kernel reloads `CM710X.bin` in a work at `PM_POST_SUSPEND`, but the mixer (EQ, formats, routes, volume) is back at its power-on values and PipeWire holds a dead stream. | `quest1-standby --wake` (detached unit) runs `holo-audio start` after resume: idempotent, it re-sets the mixer and the UCM route (PipeWire is restarted only at boot since 2026-12-16: Steam never reconnects to a restarted one). Mixer writes block until the firmware is back (the driver's completion). Since 2026-12-16 also `kernel/codec-resume-sync.patch` (the codec's register cache written back). |
| Fan stays on | `fan_resume()` powers the fan up unconditionally, and since `kernel/fan-curve.patch` the poll keeps level 1 with the panels off (it used to switch off with the screen). | `kernel/fan-standby.patch`: a `standby` attribute (`/sys/class/hwmon/hwmon*/standby`); while set and every thermal zone is below the start of the curve the fan is off and `fan_resume` leaves it off. `quest1-standby` sets it once it is about to suspend and clears it on the way out. Needs the new kernel (boot image); without it the file is missing and nothing changes. |
| Power LED stays on | The 2026-11-03 observation predates `q1-led` (2026-12-04), which turns the LED off in standby unless charging (`/run/quest1-standby`, polled every 0.25 s; the first suspend is 3 s after the flag). | Nothing new. The script logs the LED's channels before the first suspend; if they are not 0 on battery the log shows it. Do not write the LED sysfs from the script: q1-led writes only on change and would not repaint after the wake. |

## The session now (2026-12-16: the sleep by default)

The behaviour the user asked for (2026-12-16), after reading what a stock Quest 1 and a Steam Frame do (below):

1. Steam's Sleep (the power button's short press, the power menu, Steam's "sleep after" setting once the headset is
   off the head, which `quest1-powerbutton` applies: "Steam's automatic sleep" below) →
   logind `Suspend` → `systemd-suspend.service` → `/usr/local/sbin/quest1-standby`, as on the Frame (steamclient's
   `SuspendSystem` calls logind; logind's `PrepareForSleep` puts SteamVR in its standby first).
2. Flag `/run/quest1-standby` (panels off, LED off unless charging), ovrstub `SIGUSR2`. 3 s settle (a press wakes).
3. Then, the awake standby too: wait for a previous wake worker (flock), fan standby on, **Meta's stack stopped**
   (cameras, controllers and their tracking off: issue #25), **Bluetooth off** (the adapter's rfkill, `hci0`), the
   **Wi-Fi connected in power save** (NetworkManager woken again: it disconnects on `PrepareForSleep`; WoWLAN
   `disconnect` so that the chip keeps the link through the suspends), the proximity sensor's handle opened when
   "Wake up when the headset is put on" is on (the Oculus Quest settings page, on by default), **the apps frozen**
   (Steam, SteamVR and its dashboard, the desktop in VR, the user's session, chosen by systemd cgroup: uid 1000 is
   also Android's "system", which Meta's services and the modem's helpers run as; a cgroup v1 freezer, the kernel has
   no v2 freeze).
4. Loop: the kernel suspend (`mem`) by default. While a wakeup source is held (a PC on the USB port holds
   `a800000.ssusb`), the awake standby, tried again every 10 s: unplugged during the sleep, it suspends; plugged in,
   the next wakeup leaves it awake. The RTC alarm is set to the next timer:
   - the Wi-Fi's connected stage ends after `wifi=` seconds (600): its radio off;
   - the battery check: every `check=` seconds (1800), every 10 min under 15 %, every 2 min near the power-off level,
     every 5 min while charging (awake 1 s so that q1-led paints the charge's colour: red under 10 %, orange, green);
     **power off at `lowbat=` % (5) or less when not charging**. If sleep starts on
     battery at or below the configured threshold, only 2 % or less can trigger shutdown during the first 10 min
     (a lower configured threshold still wins).
   On return from a suspend: the RTC → the timers, suspend again; the power button or the headset put on (a press or
   a PROX_ON after the resume) → leave; anything else → counted, suspend again (the storm guard as before).
5. Exit: the apps thawed and the flag gone first (Monado lights the panels), then the wake worker (audio beside
   Meta's stack), the proximity handles closed once Monado holds its own, fan standby off, the RTC alarm off,
   Bluetooth (its UART's runtime PM back to `on` first) and the Wi-Fi's radio back as they were; one line in the log
   (resumes by button, prox, RTC, other).

`/etc/quest1-sleep` (optional): `awake` (never the kernel suspend; `quest1-standby --disable` writes it, `--enable`
empties the file), `check=S`, `lowbat=P`, `stack=stop|keep`, `wifi=S` (0: connected all along). `deep`, which older
versions wrote, is the default.

### What a stock Quest 1 and a Steam Frame do (2026-12-16, read on their images, read-only)

- Quest 1 (Meta's Android 10 build): `VrPowerManagerService` (oculus-system-services.jar) drives RUNNING / STANDBY /
  SLEEP; the SLEEP state is a kernel suspend (the Android suspend HAL), woken by the power key, the SyncBoss MCU's
  wake GPIO (proximity), the RTC and the charger. The controllers are put to sleep explicitly: OVRRemoteService's
  `runningToStandby` / `standbyToSleep` → the sensors HAL's `sleepController` → libsyncboss `syncboss_input_sleep`
  (our standby never did that: issue #25; stopping the stack does it now). The Wi-Fi stays associated in firmware
  power save (`WCNSS_qcom_cfg.ini`: `gEnableImps`, `gEnableBmps`, `gEnablePowerSaveOffload=2`). An idle timer powers
  it off after long sleeps (the user wants a power-off at low battery only). Not found: the timers' values, Bluetooth,
  the fan and the LED in sleep.
- Steam Frame (SteamOS 0.5.9's rootfs, rebuilt from Valve's public OTA): logind ignores the power key;
  `steamos-powerbuttond` sends `steam://shortpowerpress`; steamclient calls logind `Suspend`; the stock
  `systemd-suspend` (deep suspend: a sleep hook re-spreads the Wi-Fi interrupts after CPUs 1-7 were unplugged);
  vrserver holds a logind delay inhibitor and puts its drivers in standby on `PrepareForSleep`; the tracking FPGA's
  unit `Conflicts=suspend.target` and is started again after; NetworkManager `wifi.powersave=2`, no WoWLAN (the
  Wi-Fi does not wake it); Bluetooth's scan slowed in suspend; wakeups: the power key and Valve's USB devices; the
  LED by its own daemon. The apps are frozen by the kernel's suspend, nothing more.
- The Wi-Fi's interrupts: q1-cpuset puts them on CPU 7 at each of its passes, so a resume that moved them is mended.

## Review (2026-12-15, read-only, Opus 5.5) and what changed after it

Fixed: the wake worker runs each step on its own (a failing audio step left the stack stopped, and the next sleep then
never started it); `stack=keep` still sends ovrstub RUNNING; the RTC alarm is re-armed before every suspend (one that
fired while awake ended the battery checks); the low-battery power-off goes to PID 1 (`systemctl --job-mode=
replace-irreversibly start poweroff.target`: logind refuses while the suspend runs) before the flag goes; sound: the
codec's register cache is not invalidated by its suspend, so equal values never reach the chip: the worker waits for the
mixer, writes each codec control to another value and back, then runs `holo-audio start`; SIGTERM runs the cleanup and the
drop-in has `ExecStopPost=rm -f /run/quest1-standby` (a stale flag makes every power press count as the wake press);
the button is read right before each suspend; `SLEEPFILE` is written before the stack stops; no kernel suspend at all unless
the stack was stopped or idle (Monado reading SyncBoss itself would get its stream restarted under it); the fan patch powers
the fan up again in the poll when a zone is hot while `standby` is set.

**Monado's `/dev/syncboss_powerstate0` handle** (`prox_fd`) kept the MCU's proximity wake on: touching or moving the headset
woke the MCU (irq, 2 s wakeup source) and nothing sent it back to sleep. `update_worn_locked` (comp_window_mdp_panels.c)
now closes it when `/run/quest1-standby` appears and opens it again at the wake (the driver reports its last proximity
state to a new handle; `QUEST1_IGNORE_PROX=1` is respected). The edit is in the source copy and in
`src/monado/quest1-monado.patch` (a new file there: its hunk header is 591 -> 607 lines). **Not built**: Monado is built on
the headset (AGENTS.md section 5). After the build check that the panels still follow the proximity sensor, and in dmesg
for "Asserting MCU reset" (the last close puts the MCU in reset; the wake gpio is armed permanently).

### Second review (2026-12-16, before the merge)

- The battery check could still be skipped: an alarm that came due while the system was awake (a held wakeup source,
  the storm guard's 10 s pause) was re-armed before the next suspend without reading the battery, and after the resume
  it was not due any more. In a storm of wakeups, the case the check is for, the headset could run flat. The check
  (`battery_low`) now runs there too; `tests/test_sleep.py` has the case (it fails on the earlier script).
- `holo-android-tracking wake` removed `SLEEPFILE` before starting the stack: if the start failed, the next sleep found
  the HAL inactive, said "idle" and suspended with a half-started stack, and nothing started it again. `SLEEPFILE` now
  stays until the sensors HAL and trackingservice are both active (the wake reports a failure otherwise), and a sleep
  with `SLEEPFILE` still there stops whatever is left, so the next wake tries again.
- (2026-12-24) The same "idle" was said of a sensors HAL that had died. Its unit does not start it again (`Restart=no`: it owns
  SyncBoss); only trackingservice, should it end too, brings it along. Left without it, no sleep brought the tracking back. A
  sleep now takes a failed HAL for a stack to stop, and the wake starts it all again (`tests/test_boot_units.py`; not tried on the
  headset with a HAL that died, nor is it known what trackingservice does then).
- `/run/quest1-standby-wake` (the time the standby let go of the wake press) was written but read by nothing:
  `quest1-powerbutton` now skips a press that comes within 1 s of it, on top of the flag it already watched.
- The tests ran only on Linux (`CLOCK_BOOTTIME`, `O_NONBLOCK`, `fcntl`): they replace those now and pass on macOS and
  Windows too.
- The wake worker starts Meta's stack without the shared restart lock (`/root/q1restart.sh`): kept, the lock is for
  people and agents working on a development headset and is not part of an installed image.

## Measuring the drain

- `quest1-standby --report`: the last log lines, the kernel's `suspend_stats`, the wakeup sources that woke it, the SoC
  sleep counters it can find (rpm/rpmh/system_sleep stats: *XO shutdown and VDD min counts must grow during a sleep*),
  the battery.
- The sleep log (`/userdata/quest1-sleep.log`, else `/var/log/quest1-sleep.log`), one line per session:
  `slept 3600 s, CPUs awake 14 s (0.4 %), resumes button 1 rtc 2 other 3 {names}, battery 80 -> 80 %, charge -1.9 mAh = -1.9 mA mean`.
  The irq names in it are how the wake classification (`NOT_BUTTON` in the script) gets corrected after the first run.
- A good result is a mean under ~10 mA (Meta's own standby is a few mA to a few tens): 3 % a day or less on this
  battery. The first things to look at when it is higher: CPUs awake over 1 %, the `other` resumes and their names,
  Wi-Fi (NetworkManager disconnects at PrepareForSleep; if the chip stays powered it dominates), Bluetooth (the UART
  clock is held awake while the system runs, `docs/bluetooth.md`; its chip stays powered), the modem (never stop it).

## The first kernel suspends (2026-12-16, with the user, boot image with fan-standby.patch)

What was checked: on USB the session stays in the awake standby ("wakeup sources held: a800000.ssusb"), the fan at
0 RPM, the LED green while charging, 47 processes frozen, Bluetooth blocked, the Wi-Fi in power save. Unplugged, it
suspends within 10 s ("wakeup sources released: suspending"). The first try is usually refused: `c171000.uart`
(Bluetooth's UART, blocked but still clocked) fails its noirq suspend with -EBUSY, and the codec's firmware download,
cancelled by the suspend, makes the next try last 4 s; the third goes through. The first sleep lasted 2 min 19 s; the
application CPUs were in XO shutdown 138 s of it (`rpm_master_stats` APSS). The whole SoC never reached vlow/vmin
(`rpm_stats` counts 0): SLPI and SPSS never voted the XO off. To compare with Android before the overnight drain.
After the wakes: tracking (Meta's stack, ~7 s), Wi-Fi, Bluetooth, the apps, the fan back.

What it found, each fixed in its own commit:
- Steam stayed silent after a wake: `holo-audio start`, run again for the codec's mixer, restarted PipeWire, and
  Steam's web helper never reconnects its audio. It restarts PipeWire only when it made the card (at boot).
- The whole system played much quieter after a wake: the codec's "Speaker Volume" was 2,0 (about -16 dB) instead of
  23,23. The nudge read the channel count ("; type=INTEGER,...,values=2,...") as the control's value and wrote it
  back. Also `kernel/codec-resume-sync.patch`: the codec driver resets the chip in its suspend and never marked its
  register cache dirty; the cache is now written back once the firmware is reloaded. With it, the codec's registers
  read from the chip (the regmap's `cache_bypass`) were the same before and after a suspend, except that volume and the
  output's power bits.
- Putting the headset on woke the SoC (wakeup irq "syncboss0") and nothing more: the MCU does not stream while Meta's
  stack is stopped, so the driver sends SYSTEM_UP alone (no wake reasons on the Quest 1). quest1-standby opens
  `/dev/syncboss0` for up to 1.5 s on SYSTEM_UP; the MCU then tells the proximity state (~0.4 s).
- The panels lit 1.9 s after the put-on was seen: quest1-standby removed its flag last, and closed its handles before
  Monado opened its own, so Monado was told SYSTEM_DOWN and waited for the sensors HAL. The flag now goes right after
  the thaw and the handles stay open until Monado holds its own: 0.55 s (mostly mdss powering the panels on). The
  sound now comes back beside Meta's stack, not before it (the tracking was ~3 s later).
- `--report` crashed on a debugfs stats file holding bytes that are not UTF-8.

Then a 19 min sleep unplugged, nobody connected: the Wi-Fi off after 604 s ("wifi off after 604 s asleep"), 3 wakes by
Wi-Fi traffic (`WLAN_CE_2`) and 1 by the PMIC's battery temperature (`batt-temp-delta`) before it, none after; CPUs
awake 56 s of 1162 (mostly the 10 s settle before the suspend and the wake), -17.8 mA mean, 94 -> 94 %. While the
Wi-Fi is on, an ssh session wakes it about once a second: measure the drain without one. The button wakes with
`qpnp_kpdpwr_status`, a put-on with `syncboss0`, both as the script expects. The charging sound plays while asleep
(PipeWire is no longer frozen, a kernel wake lock while it plays).

## Why the SoC never reaches vlow/vmin (2026-12-16, compared with Horizon OS)

**Corrected on 2026-12-23** (last section): the SLPI and the SPSS are not what holds it. What was measured here stands, the
conclusion drawn from it does not.

During a suspend the application CPUs go into XO shutdown (APSS in `rpm_master_stats`), the modem and the ADSP too,
but the whole SoC never reaches its lowest modes (`rpm_stats` vlow and vmin, count 0): the RPM needs every master to
vote the XO off, and two never do.
- SLPI (the sensors DSP): Meta's device tree disables its loader (`vs1.dtsi`: `qcom,ssc@5c00000 { status =
  "disabled"; }`), so the Quest 1 never boots it, under Horizon OS either: its sensors go through the SyncBoss MCU.
  `slpi_v1.*` is on the firmware partition all the same. Its RPM master stays "active" (`active_cores 0x1`, no
  shutdown).
- SPSS (the secure processor): `OFFLINING` (never loaded) on both systems; Horizon OS has no `spdaemon` and no init
  script that loads it (`spss2p.*` / `spss2h.*` are on the firmware partition).

Horizon OS, booted with Magisk (`fastboot boot tools/magisk/magisk_patched.img`), the same 5 min asleep unplugged:
the same two masters never shut down, vlow and vmin 0, and the system did not even suspend (`suspend_stats` success
0, fail 14, one failed freeze; APSS never in XO shutdown). So Meta's own sleep keeps the application CPUs awake;
ours puts them in XO shutdown. Going below would mean booting the SLPI (a device tree change in our kernel) and the
SPSS ourselves: untried, open in its own issue.

The first suspend attempt of each sleep was refused by `c171000.uart` (Bluetooth's UART, -EBUSY: msm_serial_hs fails
the noirq suspend of a port it holds active and forces only the second attempt; quest1-bt keeps its runtime PM off).
quest1-standby now puts it back to `auto` while Bluetooth is blocked: the next sleep suspended at the first attempt.

## Steam's automatic sleep (2026-12-16)

Steam's "sleep after" setting (`config.vdf`, `system`: `IdleSuspendBatterySeconds`, `IdleSuspendACSeconds`; 0 =
never) never fired: the user set 1 min on battery and put the headset down, it stayed awake. Steam's
CSleepController counts the idle time of its logind session (steamclient: `GetSessionByPID`, `IdleHint`,
`IdleSinceHintMonotonic`), and Steam runs as a system service, in no session. Giving it one (`PAMName=login`, tried
with a volatile drop-in) moved Steam out of `steam.service` into a session scope (stopping the unit no longer stopped
Steam), and logind refuses idle hints on a background session. SteamVR itself reported the HMD idle (activity level
0). So `quest1-powerbutton` applies Steam's setting: once the headset has been off the head that long (Monado's
`/tmp/quest1-unworn`), counted from the latest of the removal and the last wake, it sends the same
`steam://shortpowerpress` as a short press. Checked: with 1 min set and the headset off for longer, it went to sleep
2 s after the daemon started.

## Checked on the headset, and what is left (2026-12-16)

Checked with the user, on the boot image with `kernel/fan-standby.patch` and `kernel/codec-resume-sync.patch`:
the kernel suspend unplugged and on a wall charger, the awake standby on a PC's USB and the switch both ways when it is
plugged or unplugged during the sleep, the wakes by the power button (`qpnp_kpdpwr_status`) and by putting the headset
on (`syncboss0`, the setting on and off), the sleep from the power button, the power menu and Steam's automatic sleep,
after each wake the tracking (Meta's stack, ~7 s), the controllers, the sound at its volume, Bluetooth, the Wi-Fi and
the apps, the Wi-Fi's connected stage then off after 10 min, the fan off while asleep, the LED off on battery and its
charge colours on a charger, the charging sound while asleep, the Wi-Fi's interrupts back on CPU 7 after ~20 wakes.

Left (the user chose not to run them for now):
1. An overnight sleep unplugged, then `--report`: the mean current, the CPUs' awake share, the `other` resumes. The
   19 min run above gave -17.8 mA with its awake parts; the target is under ~10 mA.
2. The low-battery power-off (procedure below), and a
   sleep started at 5 % or less. It goes through the same kernel power-off as "Shut down" from Steam, which crashed
   the headset on 2026-11-21 (docs/frame-mode.md, Power): the headset may come back in Android instead.
3. Open: a sleep animation, waking by a controller's button, the SoC's lowest modes (#102). Items 1 and 2: #103.

### The first night (2026-12-18, issue #103)

The user put the headset to sleep with the power button and woke it by putting it on 5 h 17 min later. It was on
battery, with no ssh session. The sleep log line:

`slept 18996 s, CPUs awake 73 s (0.4 %), resumes button 0 prox 1 rtc 0 other 4 {'Edge batt-temp-delta': 2,
'Edge msoc-delta': 2}, battery 80 -> 78 %, charge -245.1 mAh = -46.5 mA mean, stack stopped, wifi off, deep=True`

- The CPUs slept: 0.4 % awake, and the 4 other resumes were the fuel gauge's own events (a battery temperature step,
  a state of charge step), each suspended again at once. The Wi-Fi was off, Meta's stack stopped.
- The two battery readings disagree. The percentage lost 2 points (~70 mAh of the 3537 mAh `charge_full`, ~13 mA
  mean, ~9 % a day), the charge counter 245 mAh (46.5 mA, ~32 % a day). They did not agree before either: just after
  the wake, the counter read 72.3 % of `charge_full` and the percentage 78 %. Which one is right is not known yet; a
  run from a full charge, read at the same percentage at both ends, would settle it.
- Either way it is above the ~10 mA target. With the CPUs asleep, what is left is the SoC never going below XO on
  (`rpm_stats` counts 0 since the first sleeps, #102) and the chips that stay powered (Wi-Fi, Bluetooth, modem).
- The low-battery power-off was seen on 2026-12-19 (below); the sleep started at 5 % is still to be checked (#103).

### Checking low-battery shutdown (2026-12-18, issue #103)

Save any work first. Record the contents of `/etc/quest1-sleep` or that it was absent. Use the normal power button
sleep with the headset off your head. Keep a timer and a charger handy. A reboot into Android counts as a failed
shutdown. After each run, restore the original file (remove a temporary one if originally absent) as soon as
SteamOS is accessible, before another sleep. Check `quest1-standby --report` for the starting and ending charge,
elapsed time and `POWER OFF`. Confirm separately that the headset stayed off.

1. **First check after unplugging.** With plenty of charge, set `lowbat=100` and start sleep **while charging**.
   Wait about 30 s for standby to settle, then unplug without waking it. The first check is scheduled 5 min after
   setup because the initial reading was charging. Expect shutdown at that check. If still asleep after 6 min,
   wake it and inspect the report. Starting unplugged with this setting puts every valid charge level in the
   10 min grace period, so it cannot test normal first-check shutdown above 2 %.
2. **Starting at 5 %.** Use the default `lowbat=5` and unplug **before** starting sleep at 5 %. Checks run every
   2 min. At 3–5 % the headset should stay asleep until the first check at or after 10 min. A reading of 2 % or
   less should trigger shutdown at that check even during the grace period. If still asleep after 11 min, wake
   and recharge it. Record which condition occurred.

Host simulations in `tests/test_sleep.py` cover both plug timings and both ways the 5 % sleep ends. They check
when standby requests shutdown from systemd. The kernel power-off itself was seen on 2026-12-19 (below); the
sleep started at 5 % is still to be checked.

### A night awake, and what it found (2026-12-19, issue #103)

Put to sleep at 02:41 at 82 %, on battery; found off in the evening, 5 %. The sleep log:

`slept 40653 s, CPUs awake 40653 s (100.0 %), resumes button 0 prox 0 rtc 0 other 0 , battery 82 -> 5 %, charge
-2648.6 mAh = -234.5 mA mean, stack stopped, wifi off, POWER OFF (battery), deep=True`

- **The low-battery power-off works**: off by itself at 5 %, 11 h 17 min in, the root file system clean at the next boot.
- **It never suspended, and that night's cause is not proven.** Nothing said why: the journal is in RAM. Repeated on the
  headset, 2 to 8 min each: a plain sleep suspends; with `quest1-frame restart` run in the middle (it was, that night)
  it suspends too; with two WMR controllers turned off seconds before (what the user remembers doing that night) it
  suspends too. The next sleep that stays awake will say what held it (the sleep log, below).
- **One cause found on the way**: with the two controllers on and connected, none of 21 attempts goes through (-193 mA). The kernel names `c171000.uart`, the Bluetooth
  chip's UART: -EBUSY in suspend_noirq. The sleep turned Bluetooth off by the adapter's rfkill alone. That closes the
  adapter on the host without disconnecting its devices: the chip went on receiving from them and sending over the
  UART. Any connected device should do it, not only these controllers (only they were tried).
  Now the adapter is first turned off through BlueZ (`Powered`), which disconnects every device, then blocked; at the
  wake it is unblocked and turned on again, unless it was off before the sleep (Steam's switch). Same test, both
  controllers on: CPUs awake 18.8 % of 185 s with the Wi-Fi on (its traffic woke it 3 times), one attempt refused, the
  others through, and Bluetooth back after the wake.
- **Wi-Fi and Bluetooth stayed off at the next boot** (user). A sleep turns both off, NetworkManager and systemd-rfkill
  keep that over a reboot, and a sleep that ends in a power-off never turns them back on. The radios a sleep turns off
  are now noted in `/var/lib/quest1-sleep-radios`, and `quest1-radios.service` turns them on at the next boot when the
  note is still there (a forced power-off or a crash in a sleep too). Checked by writing the note with both radios off
  and starting the service; not yet by a real power-off.
- The sleep log now says what kept it awake (`kept awake by {'refused c171000.uart -16': 21, ...}`), and
  `suspend_stats()` reads the kernel's file (it is one file, the log said "? ?").
- On a wall charger the PMIC wakes it every 10 to 60 s (`msoc-delta`, `qcom-step-chg`) and so does `wdog-bark`, about
  every 65 s; neither on battery. Not looked into: on the charger it costs nothing.

### A night from a full charge, and #103 closed (2026-12-20)

The user put the headset to sleep with the power button from a full charge, on battery, no ssh, and woke it by
putting it on 6 h 34 min later. The sleep log:

`slept 23627 s, CPUs awake 46 s (0.2 %), resumes button 0 prox 1 rtc 0 other 4 {'Edge batt-temp-delta': 2,
'Edge msoc-delta': 2}, kept awake by {'refused ? -16': 2, ...}, battery 100 -> 95 %, charge -322.3 mAh = -49.1 mA
mean, stack stopped, wifi off, deep=True`

- It is the first night again, on a longer run: the CPUs asleep (0.2 % awake), only the fuel gauge's own events
  woke them, two suspend attempts refused with -EBUSY (no device named) and the next ones through.
- The two battery readings still disagree, from 100 %: 5 points of the percentage are ~177 mAh (~27 mA, ~18 % a day),
  the counter says 322 mAh (49 mA). Both nights give the counter ~47-49 mA, so the counter is the steady one; the
  percentage moves in steps and is recalibrated by the fuel gauge near full and empty. Either way the drain is above
  the ~10 mA target, with the CPUs asleep: what is left is the SoC staying at XO on (#102) and the radios' chips.
- What #103 asked: the overnight drain is measured (two nights, 5 h 17 min and 6 h 34 min), the low-battery power-off
  works (2026-12-19). The issue was closed on 2026-12-20 at the user's request, with that data. The sleep started at 5 % was not run on
  the headset; it is covered by the host simulations in `tests/test_sleep.py` only. The drain itself goes on in #102.

## 2026-12-22: the tracking back 1.7 s sooner after a sleep

Time from the wake to the head's position tracked again, read every 10 ms in q1trackd's shared memory (panels on at
brightness 2, `holo-android-tracking sleep`, 6 s, then `wake`): 5.74 and 5.68 s before, 3.94-4.06 s after (7 wakes).

trackingservice registers with ovrstub 2.2 s after the wake, and powers the cameras on when ovrstub says RUNNING. The
script looked for the registration once a second, then waited 2 s more before it said so. It says so before the start
now, as at the boot, where ovrstub is in RUNNING already: trackingservice gets it as it registers (`meta_up`,
device/holo-android-tracking.sh; a restart of the stack for a controller goes the same way). The rotation alone comes
back at 2.2 s, as before. What is left is trackingservice's own start and the cameras'.

Measured in passing: with the panels off the cameras have no frame sync, so the position does not come back until the
headset is put on (as before).

## 2026-12-22 (later): the world no longer turns 2 s after the wake (issue #55)

The head's position came back sooner that night (above), and the user, worn, saw the view tremble for a few seconds after a
short sleep. Read 100 times a second in q1trackd's shared memory, headset still on a table: the engine's first poses are
in a frame of its own, facing whatever way the headset faced as it started. ~2 s later it recognises the saved map and
the head turns by 83 degrees and moves by 0.35 m within 40 ms. So each wake (and each boot) showed 2 s of a world that
was not in its place, then a jump. Issue #55 ("the floor's direction seen adjusting") is this; Meta's system covers it
with its loading screen.

q1trackd now gives the head as not valid until the room is found in the engine's map, 3 s at most, at once without a saved
room (`q1settle.h`, `test_settle.c`): the panels stay on the dark blue they already show from the wake to the first pose.
The first picture comes at the same time as the jump did, in its place:

| | First pose given, s after the button | Steps over 15 mm or 2 degrees |
| --- | ---: | --- |
| before | 4.0 | 5 within 40 ms at 6.2 s, up to 0.48 m and 30 degrees each |
| now (3 wakes) | 6.3-6.9 | none |

The trembling itself was not reproduced: the headset did not move. In the user's session Meta's tracker reported dark
pictures and large corrections for ~20 s after that wake, and vrcompositor ran at 46-65 fps for the first 10 s, short of
memory (docs/performance.md, "the headset stuttered while a stream started").

**Worn the same day** (68 s of standby on battery, 53 of them suspended, the headset put on at once): no trembling seen. The
view jumped into its place after a few seconds, about as it does on Meta's system, which is fine (the user; issue #55
closed). Recorded with `wakerec.py`: the head is given as valid 2.5 s after the end of standby; from then on what is left
over a smooth motion is 0.001-0.04 degrees and under 0.1 mm on average, more when the head turns fast and no more in the
first seconds than later. One wake only.

In that recording's minute most frames were shown a refresh period late (docs/performance.md, "vrcompositor ran at 74 Hz"): what moves in
the picture lags by 14 ms then, not the view itself.

## 2026-12-22 (review): a tracking stack that did not say whether it stopped

`run_stack("sleep")` answers nothing when the stop fails or takes too long. That counted as "left running": the wake only sent
SIGUSR1, and whatever part of the stack had been stopped stayed so, without tracking until a restart. The wake now does both
in that case, the stack's own (which does nothing when nothing was stopped) and the signal. Found by reading; test:
`tests/test_sleep.py`. On the headset (2026-12-22) the usual case is as before: asleep, woken by the button, the stack back,
no unit failed. Not worn, the head has no position until the headset is put on (the cameras need the panels); then it
came back in 2 s. The failed stop itself was not provoked there.

## 2026-12-23: the SLPI and the SPSS do not hold the XO (issue #102)

The section of 2026-12-16 blamed the two masters that never shut down. That was an inference from `active_cores 0x1` and
`xo_count 0`. The RPM's own firmware says otherwise. Read on the PC, in Meta's `rpm.img` (`RPM.BF.1.7-00129`, the version
the modem partition's `ver_info.txt` names too); nothing was run on the headset.

**What the firmware does** (addresses in the RPM's own memory map):

- Its idle routine (0x1073c) goes to deep sleep only when the state of one resource, `/xo/cxo`, is 0. It reads no
  master's status. vlow is counted there with the XO off, whatever the rails do; vmin when the rails can go to retention too.
- Only two kinds of client exist on `/xo/cxo`: a master, made at that master's first request for the clock (`clk0` 0; the
  adapter, 0xa6b0 and 0xb2c0), and the RPM's clock driver, `ClockRPM` (0x129b4), which votes as long as one of its clock
  domains is on (0x1146c, 0x112d8; domains with flag 0x200 are left out). In practice, taken from what these clocks are and
  not traced domain by domain: while any master still votes for a bus (snoc, cnoc, bimc, aggre...).
- At its start the RPM votes the XO for the application CPUs only (0x25282: `clk0` 0, master 0). A master that never
  started has sent nothing, so it has no client and no vote.
- `active_cores` is set by the master's power-up interrupt (0xb000). `xo_count` counts the times a master took its vote back
  (0xe740): 0 is what a master that never voted shows, as well as one that never let go. Only the next counter tells them apart.
- "client votes" of `rpm_stats` is the history of those votes (0x107c8): a byte per state, the newest lowest, bit 0 APSS,
  1 MPSS, 2 ADSP, 3 SLPI, 4 TZ, 5 SPSS, and 0x80 when a client that is no master votes: `ClockRPM`.

The two routines were then run from the image in an emulator (Unicorn; the clock, the interrupt mask and the wake-up time
were stubs): five masters (not TZ) voting one by one give the bits above and their history; `ClockRPM` alone gives 0x80; with
`/xo/cxo` at 1 the idle routine halts with the XO on, at 0 it takes the deep sleep path. What the headset still has to
confirm: bits 3 and 5 of "client votes" are 0 there (`socsleep.py now`, below).

**So what holds it is one of**: a bus clock still voted for the sleep (by the kernel or by another master), the modem or the
ADSP not letting go at the same time as the application CPUs (each does at some time, which is all that was measured), or TZ.
Which one is not known yet: "client votes" was never written down.

**Starting the SLPI or the SPSS would not help**, and is not worth its risk. It adds a voter to the XO where there is none. For
whoever wants them for another reason:

- SLPI: enabling `qcom,ssc@5c00000` alone is wrong. Meta also disabled its memory (`vs1-reserved-memory.dtsi`, `&pil_slpi_mem`),
  so the loader would take 15 MB of ordinary kernel memory (`pil_alloc_region`, `dma_alloc_attrs` without a region) and
  TrustZone would then lock them under the kernel. The layout still has the hole it had, 0x8bb00000-0x8ca00000, exactly the
  image's 15 MB. The firmware for this chip is `slpi_v2.*` (`msm8998-v2.dtsi`), on the partition beside `slpi_v1.*`.
- SPSS: its loader is enabled and its 7 MB are reserved in Meta's kernel; only the firmware's name is missing (`spss2p`).
- Both images carry the same Oculus signature, HW_ID and OEM_ID as `adsp.mdt`: they should authenticate.

**To measure**: `tools/headset-dev/socsleep.py` (`tests/test_socsleep.py`). `now` reads who votes, awake. `sleep` waits for real
suspends and says for each who held the XO, how long each master gave it up, and which bus clocks the kernel still voted for the
sleep, with their users (the kernel's own `clk/debug_suspend`, put back after). Run on the headset the same day: the next section.

| It says | Then |
| --- | --- |
| held by: bus clocks, and a clock is listed | our kernel's vote: the listed user must drop it in its suspend |
| held by: bus clocks, none listed | another master's bus vote: look at how long the modem and the ADSP gave the XO up |
| held by: ADSP | the audio path: a stream or a clock of the audio DSP left open in the sleep |
| held by: MPSS | the modem; it can't be stopped, so what it is asked to do in the sleep is all there is to change |
| held by: SLPI or SPSS | something did vote for them, and the reading above misses it |
| reached vlow/vmin | it depends on the sleep: compare with one that does not |

## 2026-12-23 (night): the SoC reaches its lowest mode, a third less current asleep (issue #102)

`socsleep.py` over two real sleeps, unplugged (20 s and 145 s): the application CPUs and the modem gave the crystal up all
along, no bus clock was voted, the ADSP never gave it up. Three faults, found one behind the other:

1. **The sound output kept the audio DSP awake.** PipeWire's output runs all the time, silence between sounds (docs/audio.md,
   2026-11-08), and every link of the sound card has `ignore_suspend`: the kernel leaves the stream running in a suspend.
   Found awake, one user of the DSP at a time: with the tracking running the DSP never lets go; with the tracking stopped it
   does not either, until the output is closed: then it gives the crystal up 6.0 s of 6.0 (four windows). `adsprpcd` changes nothing.
   quest1-standby now closes the output and the microphone before each suspend (`pactl suspend-sink`, PipeWire stays: Steam's
   sound never comes back after its restart), again after a charging sound opened them, and opens them after the wake with 0.1 s of
   silence, as quest1-jack does after a crash of the DSP. That alone fails with a stream in use, a game's sound or a microphone:
   PipeWire opens a suspended node again at once (ten sleeps, 0 s in vmin). So the card's two devices are first shut to its user
   (mode 0600, root's); PipeWire says "Permission denied" and the streams wait, at no CPU. Switching the DSP's routes off instead
   stops the sound but leaves the DSP awake. `q1-chargesound` asks for the sound first when asleep (`quest1-standby --sound-back`).
2. **The RTC never woke a sleep.** `set_alarm` wrote `/sys/class/rtc/rtc0/wakealarm`, which does not exist here: the PMIC's
   driver registers its clock before it says that it can wake the system, and sysfs hides the file. `rtc 0` in all 53
   sleeps of the log. So the battery check (**the power-off at 5 %**) and the end of the Wi-Fi's connected stage ran only when
   something else woke the headset: the power-off seen on 2026-12-19 came in a night that never suspended. The alarm now goes
   through `/dev/rtc0` (`RTC_WKALM_SET`).
3. **A camera's PHY left on for good.** The DSP asleep, the application CPUs held the crystal instead: `debug_suspend` listed the
   clocks of the third CSI PHY. Two of the four cameras share it, with a count of two; when the camera process ends with its
   cameras on (a restart of the tracking, a crash), the kernel's shutdown call takes one away. The PHY then stays on until the next
   reboot, in every sleep. A sleep by itself does not cause it: ovrstub's SLEEP turns the cameras off first.
   `kernel/camera-csiphy-release.patch` drops all the references at the shutdown. **Not run yet**: it needs the next boot
   image. For the measurements below the count was put right by hand (the driver's own release call, the stack stopped).

With the three, the whole SoC reached vmin for the first time (its count had been 0 on every boot so far). 8 min each, one after the
other, Wi-Fi off, the USB session and the charger's input switched off by software (`dwc3`'s `mode`, the battery's `input_suspend`),
woken by the RTC; the current is the fuel gauge's charge counter over the suspended part alone:

| | Crystal given up by the ADSP | SoC in vmin | Current asleep |
| --- | ---: | ---: | ---: |
| the output left open (as before) | 0 s of 456 | 0 s | 43.5 mA |
| now | 457 s | 445 s of 444 | 29 mA (28.7 and 29.0) |

The 43.5 mA agree with the two nights (46.5 and 49.1 mA, their awake parts included). 29 mA is about 0.8 % of the battery an hour
(`charge_full` 3875 mAh), 1.1 % before. The cable stayed in: a night unplugged has still to confirm it.

**Ten sleeps in a row** (25 s asked, the Wi-Fi connected, a silent stream playing and the microphone read all along): woken
10 times of 10, 7 to 15 s suspended in each and all of it in vmin (within the 1 s of the counter). After each one: the same
processes and streams, both PCMs running, the microphone's bytes flowing, Meta's three units, Bluetooth, the Wi-Fi and the USB
network back, no unit failed but the ssh sessions that the dropped USB had cut. The tracking, panels on at the minimum: the first
pose 6.7 and 7.2 s after the end of standby with the sound closed, 6.9 and 7.0 s without, then 5000 poses of 5000 with their
position. All silent, the output muted: how the first sound after a wake is heard, and Steam's own sounds, are still to be
listened to. The charging sound asleep was not played either, only the call that opens the card for it.

**Next, not done**: the Bluetooth chip stays powered in a sleep (only its adapter is off). With `quest1-bluetooth` stopped, one
sleep of 166 s read 26.6 mA, so 2 to 3 mA less; it would cost ~13 s before Bluetooth is back after the wake. While the Wi-Fi is
connected (the first 10 min), traffic for the headset wakes it every 5 to 10 s.

To sleep for real with the cable in: `none` in `/sys/devices/soc/a800000.ssusb/mode` (back: `peripheral`), 1 in the battery's
`input_suspend` (back: 0), `QUEST1_STANDBY_MAX=<seconds>` in a volatile drop-in of `systemd-suspend.service`, then `systemctl
suspend`. From a unit on the headset that puts all of it back, never from ssh: the USB network goes with it.

The first suspend also came 10 s late in every sleep, awake at ~450 mA: the MCU holds the system for 2 s after its stack
stopped, and the next try was 10 s away. It is 1 s now, for the first ten tries; a USB port held is still tried every 10 s.
The sleep log's line now says `SoC at its lowest N s`: a sleep that misses it shows at once.

## 2026-12-23: the power button did nothing on an installed headset

The owner, on a headset installed by the app: a short press no longer put it to sleep, holding the button no longer opened the
power menu. `quest1-powerbutton` called `/usr/bin/steam`, which only the development image had: Holo's arm64 repositories have no
such command, so each press ended the service with `FileNotFoundError` (systemd started it again 2 s later). Steam's automatic
sleep goes through the same call, so it was dead too.

`device/holo-steam-session.sh` now installs `/usr/local/bin/steam`: it runs the client's own program with `-ifrunning`, which hands
the link to the Steam that runs (70 ms) and never starts a second one. `steamos-add-to-steam`, Valve's own script, calls `steam` by its
name and finds it too. The service no longer ends when the call fails.

Checked on that headset: a press of 1.4 s written to the button's input device opened Steam's power menu (read in its web UI), and
the service did not restart. The owner's own short press then put it to sleep.

## 2026-12-25: no sound after a sleep that the kernel refused

The owner, minutes after a short sleep: Steam without a sound. PipeWire, Steam's stream and the PCM all ran; the codec's `Speaker
Switch` and `Headphone Switch` were both off. The kernel had refused that suspend twice with -EBUSY, **after every device was suspended**
("suspend of devices complete", then "resume of devices complete", 1 s apart), so the codec had been reset as in a real sleep. The
wake took a refused suspend for one that had touched nothing: it only opened the sound card again, and nobody turned the
speakers on. (`holo-audio output speaker` brought the sound back at once.)

Now a wake brings the whole of the sound back as soon as one suspend was tried, refused or not. Checked by a unit test
(`tests/test_sleep.py`), not yet by a refused suspend on the headset.

## 2026-12-26: what refuses a suspend with -16 is a packet (#186)

The kernel says -EBUSY with no device when a wakeup comes while the devices go down (`pm_wakeup_pending`). The sleep log now names it: the
interrupt (`/sys/power/pm_wakeup_irq`) and the wakeup sources that had an event since the attempt began. An older driver failure's name, which
the kernel keeps for ever, is no longer taken for the newest one's.

Eight sleeps of 30 s in a row, Wi-Fi connected, on a charger: all suspended, CPUs awake 40 to 76 %. Nearly every refusal, and most of the resumes, were
`Edge WLAN_CE_2` with `qcom_rx_wakelock`: the Wi-Fi received something. (`qpnp,fg` and `ssusb` come with it each time: they have an event
at every resume.) So nothing is broken in the suspend itself. It costs what it costs for ten minutes: the Wi-Fi is off after that, and the
nights measured had the CPUs awake 0.2 %. Not measured on battery that day. What the packets are, and whether the chip could keep them to itself, is
left to #186.
