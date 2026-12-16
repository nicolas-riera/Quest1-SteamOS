# Sleep (suspend to RAM)

Goal (user, 2026-12-15): put the headset to sleep, leave it for hours, lose little battery, and wake it with the power
button with everything working. Steam's Sleep (power button short press, the dashboard's power menu) already ran
`quest1-standby`, an *awake* standby: panels off, Meta's tracking asleep, the kernel running. The kernel suspend
(`/etc/quest1-sleep` = `deep`) was opt-in because of four faults found 2026-11-03. Since 2026-12-16 it is the default
("The session now").

## 2026-12-15: why the first attempt failed, read from Meta's kernel sources

Sources: facebookincubator/oculus-linux-kernel at the commit `tools/build-boot.sh` builds
(`drivers/staging/oculus/mcu/syncboss/syncboss_spi.c`, `sound/soc/codecs/cm710x.c`, `drivers/platform/oculus/vs1-board.c`).
**None of this was run on the headset: it was off the USB at the time (see "Not tested").**

| Fault seen 2026-11-03 | Cause in the sources | What is done |
| --- | --- | --- |
| Tracking lost, head spinning | `syncboss_suspend()` stops the SPI stream when `streaming_client_count > 0` and `syncboss_resume()` starts it again under the same clients (`do_syncboss_resume_work`). The sensors HAL and trackingservice keep their file descriptors and read a stream that restarted (new MCU boot, sequence and timestamps reset). Android's power manager closes those clients before it suspends. | `quest1-standby` stops Meta's stack (`holo-android-tracking sleep`) before the first suspend and starts it again after the wake (`holo-android-tracking wake`, the same sequence as `restart`: ~15 s). With no client the driver does nothing at suspend and the MCU is already asleep (the last close sends it its shutdown message and waits for it). |
| Proximity wakes the headset while worn | The MCU's wakeup GPIO is a wake irq (`irq_set_irq_wake`, line ~2284) and the prox wake is enabled whenever a `/dev/syncboss_powerstate0` handle is open (`powerstate_client_count`, `push_prox_cal_and_enable_wake`). The old session suspended with the HAL (and Monado) holding it, and `eat_prox_on_events` only hides PROX_ON from clients, it does not stop the wake. | The HAL is closed (above). **Monado still holds the powerstate handle** (`prox_fd`, `comp_window_mdp.c`): the MCU's prox wake can still fire. Handled as a spurious wakeup: classified by its irq, suspended again at once, counted in the log. Closing Monado's handle while `/run/quest1-standby` exists would remove the cause (open point). |
| No sound | The CM7104 codec's suspend powers its regulators off and resets its DSP (`cm710x_codec_suspend`); the kernel reloads `CM710X.bin` in a work at `PM_POST_SUSPEND`, but the mixer (EQ, formats, routes, volume) is back at its power-on values and PipeWire holds a dead stream. | `quest1-standby --wake` (detached unit) runs `holo-audio start` after resume: idempotent, it re-sets the mixer, the UCM route and restarts PipeWire. Mixer writes block until the firmware is back (the driver's completion). |
| Fan stays on | `fan_resume()` powers the fan up unconditionally, and since `kernel/fan-curve.patch` the poll keeps level 1 with the panels off (it used to switch off with the screen). | `kernel/fan-standby.patch`: a `standby` attribute (`/sys/class/hwmon/hwmon*/standby`); while set and every thermal zone is below the start of the curve the fan is off and `fan_resume` leaves it off. `quest1-standby` sets it once it is about to suspend and clears it on the way out. Needs the new kernel (boot image); without it the file is missing and nothing changes. |
| Power LED stays on | The 2026-11-03 observation predates `q1-led` (2026-12-04), which turns the LED off in standby unless charging (`/run/quest1-standby`, polled every 0.25 s; the first suspend is 3 s after the flag). | Nothing new. The script logs the LED's channels before the first suspend; if they are not 0 on battery the log shows it. Do not write the LED sysfs from the script: q1-led writes only on change and would not repaint after the wake. |

## The session now (2026-12-16: the sleep by default)

The behaviour the user asked for (2026-12-16), after reading what a stock Quest 1 and a Steam Frame do (below):

1. Steam's Sleep (the power button's short press, the power menu, Steam's own sleep when the headset is taken off) →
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
     **power off at `lowbat=` % (5) or less when not charging**. Put to sleep at 5 % or less: at 2 %, or after 10 min.
   On return from a suspend: the RTC → the timers, suspend again; the power button or the headset put on (a press or
   a PROX_ON after the resume) → leave; anything else → counted, suspend again (the storm guard as before).
5. Exit: the apps thawed, Bluetooth and the Wi-Fi's radio back as they were, fan standby off, the RTC alarm off, the
   wake worker (audio, Meta's stack), the flag goes; one line in the log (resumes by button, prox, RTC, other).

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

## Not tested (needs the headset)

Checked on the headset (2026-12-16, PR #99's scripts and Monado change installed): the awake standby (Monado lets go
of the proximity handle and takes it back), Meta's stack's sleep/wake (tracking back in 7 s, the controllers back).
Then the new session in its awake standby (`awake wifi=0`, 60 s): Bluetooth's adapter blocked and back, 63 processes
frozen and thawed (that first version chose them by uid; now by cgroup), Meta's stack stopped, the proximity handle
held by quest1-standby alone (the HAL's last close put the MCU in reset, the handle woke it again, prox calibration
pushed), the wake worker started the stack. Tracking then gave no pose until the panels lit (put on: 2514 tracked poses
in the next 10 s, the room found again at once): the sensors HAL drops the IMU's samples while it cannot follow the
display's vsync ("failure to update clock drift from vsync"), which is fine for a wake, the panels light with it.
The rest, in the order to run it (the first runs with the headset on USB and someone at hand to press the button):
1. Sleep 3 times on a wall charger or unplugged (no PC on USB): does it suspend (`dmesg`, the log: not "wakeup
   sources held" / "suspend refused: ... last failed ...")? Does the power button wake it? Is the irq name of the
   button what `NOT_BUTTON` assumes (it must not match)?
2. After each wake: tracking back (head position not spinning; `journalctl -u android-trackingservice`), the
   controllers, sound (ask before playing anything), Bluetooth and the Wi-Fi back, the apps thawed (Steam, SteamVR),
   fan stopped while asleep and running again after, the dashboard.
3. The Wi-Fi's stages: connected (ping the headset during the first 10 min: answers from a suspended headset mean the
   chip kept the link; `iw phy phy0 wowlan show`), then off; WoWLAN's disconnect wakeups in the log.
4. The USB: plugged in during the sleep (stays awake), unplugged (suspends within ~10 s).
5. Sleep while worn, then take it off and put it back on: the prox wakes it; with the setting off, it does not.
   Steam's own "sleep when the headset is taken off" setting, if this Steam has one for the Frame.
6. While charging: the LED's colour (red, orange, green) changes during a sleep; a charged headset keeps sleeping.
7. A 1 h and an overnight sleep unplugged, then `--report`: the mean current, CPUs awake share, `other` resumes.
8. The low-battery power-off (`lowbat=100` unplugged: the headset powers off at the first check; set it back).
   It goes through the same kernel power-off as "Shut down" from Steam, which crashed the headset on 2026-11-21
   (docs/frame-mode.md, Power): the headset may come back in Android instead of powering off.
9. Open: a sleep animation, waking by a controller's button.
