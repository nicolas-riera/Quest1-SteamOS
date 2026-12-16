# Sleep (suspend to RAM)

Goal (user, 2026-12-15): put the headset to sleep, leave it for hours, lose little battery, and wake it with the power
button with everything working. Steam's Sleep (power button short press, the dashboard's power menu) already ran
`quest1-standby`, an *awake* standby: panels off, Meta's tracking asleep, the kernel running. The kernel suspend
(`/etc/quest1-sleep` = `deep`) was opt-in because of four faults found 2026-11-03.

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

## The session now

1. Short press / power menu → Steam → logind `Suspend` → `systemd-suspend.service` → `/usr/local/sbin/quest1-standby`.
2. Flag `/run/quest1-standby` (panels off, LED off), ovrstub `SIGUSR2` (tracking SLEEP, cameras off). 3 s settle.
3. Once (when `deep`): wait for a previous wake worker (flock), fan standby on, stop Meta's tracking stack, arm the RTC
   alarm (`check=` seconds), `sync`.
4. Loop: refuse to suspend while a wakeup source is held (a PC on the USB port holds `a800000.ssusb`: sleep on a wall
   charger or unplugged), write `mem` to `/sys/power/state`. On return read `/sys/power/pm_wakeup_irq`:
   - the RTC alarm → read the battery; **at or under `lowbat=` % and not charging, power off** (a suspended headset
     that runs flat dies mid-write on its loop-mounted root); otherwise re-arm and suspend again;
   - the power button (a press event within 1 s of the resume, 0.3 s when the irq's name says it was something else)
     → leave;
   - anything else (the MCU, the charger, the modem...) → counted, suspend again at once. 20 of them in a minute →
     10 s pause (storm guard); a refused suspend retries after 1 s, then 10 s.
5. Exit: fan standby off, RTC alarm off, a detached `quest1-sleep-wake-*` unit (`quest1-standby --wake`) redoes the audio
   and restarts Meta's stack, the flag goes (panels light at once, tracking is back ~15 s later), one line in the log.

`/etc/quest1-sleep`: `deep` (the old single word still works) plus `check=S` (default 1800, 0 = no RTC wake),
`lowbat=P` (default 5, 0 = never power off), `stack=stop|keep` (keep = leave the tracking stack running: the old
behaviour, expected to break tracking). `quest1-standby --enable` writes `deep check=1800 lowbat=5 stack=stop`,
`--disable` empties it. It stays **opt-in** until it has been run on the headset.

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

## Not tested (needs the headset)

Everything above. In particular, in the order to run it:
1. `quest1-standby --enable`, sleep 3 times on a wall charger (no PC on USB): does it suspend (`dmesg`, the log: not
   "wakeup sources held" / "suspend refused: ... last failed ...")? Does the power button wake it? Is the irq name of
   the button what `NOT_BUTTON` assumes (it must not match)?
2. After each wake: tracking back in ~15 s (head position not spinning; `journalctl -u android-trackingservice`), sound
   (ask before playing anything), fan stopped while asleep and running again after, LED, the dashboard.
3. A 1 h and an overnight sleep unplugged, then `--report`: the mean current, CPUs awake share, `other` resumes.
4. Sleep while worn, then take it off and put it on the desk: does the prox wake it (log `other` with the MCU's irq)?
5. Whether `/sys/class/rtc/rtc0/wakealarm` really wakes it (`check=60` for a test), and that a charged headset keeps
   sleeping.
6. The low-battery power-off (set `lowbat=100` unplugged to see the headset power off at the first check; set it back).
   It goes through the same kernel power-off as "Shut down" from Steam, which crashed the headset on 2026-11-21
   (docs/frame-mode.md, Power): the headset may come back in Android instead of powering off.
7. Open: Wi-Fi/Bluetooth chips powered in suspend, a sleep animation, an
   automatic sleep after N minutes unworn (Meta does it), waking by the left/right controller's button.
