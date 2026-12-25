# Audio on native Holo (speakers, 3.5 mm jacks, microphones)

Install: `device/holo-audio.sh install` on the headset (as root, idempotent). It installs
PipeWire (pipewire, pipewire-pulse, pipewire-alsa, wireplumber) and alsa-utils, an ALSA UCM2
profile for the Quest's sound card, `/usr/local/sbin/holo-audio`, `holo-audio.service` (written
but **not enabled**: see "Booting the ADSP"), the volume-button daemon (`quest1-volkeys.service`,
enabled), and enables the PipeWire user units for every user (`systemctl --global`).
`holo-audio status` prints the card, the ADSP state and the key mixer controls.

## Hardware path

```
app -> PulseAudio API -> pipewire-pulse -> PipeWire -> ALSA hw:0,0 (FE "MultiMedia1")
    -> ADSP (q6 ASM -> ADM/COPP -> AFE, over APR/glink "lpass")
    -> primary MI2S (PRI_MI2S_RX / PRI_MI2S_TX, 48 kHz, S24_3LE, 2 ch, SoC is master, 19.2 MHz MCLK)
    -> C-Media CM7104 DSP codec (driver cm710x, I2C 8-002c + SPI) -> speaker amp / headphone driver
```

- No WCD/Tasha/Tavil codec and no WSA amplifiers are used on this board (`vs1`), even though the
  kernel builds them. The DT card is `soc/sound-vs1`, compatible `qcom,msm8998-asoc-snd-cm710x`,
  model `msm8998-cm710x_pvt_revB-snd_card`; machine driver `sound/soc/msm/msm8998.c`
  (`CONFIG_VS1_BOARD`: the PRI_MI2S back ends use the cm710x codec instead of the stub codec).
- Two 3.5 mm jacks (left and right side of the headset), each with a detect GPIO
  (`cm710x,left/right-jack-detect-gpio`); both feed one ALSA jack control, **`Headphone Jack`**
  (plugged = either jack). There is no headset-mic detection: the mic is always the built-in array.
- The CM7104 is a small DSP with its own firmware, `CM710X.bin` (`/system/vendor/firmware`), which
  the codec driver downloads over SPI (`cm710x_spi`) when the card is instantiated (`request_firmware`, via
  `/run/fw`). It also holds Meta's speaker EQ (20 bands + pre-gain).

## Why there was no sound card

At boot the machine driver probe defers forever (`ASoC: platform (null) not registered`): the
`msm-pcm-voice`, `msm-voip-dsp` and `msm-compr-dsp` platforms need `msm_audio_ion`, and these are
child devices of the APR node that `apr.c` only creates (`of_platform_populate`, 100 ms after
`apr_adsp_up`) once the ADSP runs. Android boots the ADSP from `init.monterey.rc`
(`on late-fs: write /sys/kernel/boot_adsp/boot 1`); nothing does that on native Holo. So the only
missing step is:

```
echo 1 > /sys/kernel/boot_adsp/boot     # adsp-loader -> subsystem_get("adsp") -> PIL (TZ) loads /run/fw/adsp.*
```

after which the deferred probes complete, the card registers (`/proc/asound/cards`) and the codec
loads its firmware. `holo-audio start` does it once per boot, after `holo-android-blobs`
(firmware path) and `android-modem` (pd-mapper/qrtr-ns/tftp_server, which serve the ADSP's
protection-domain list and remote file system), and sets the ADSP's `restart_level` to `RELATED`
first so an ADSP crash only restarts the ADSP. It never touches the modem subsystem, and nothing
may ever write `0` to that file (`adsp_loader_unload` -> `subsystem_put` shuts the ADSP down).

ACDB calibration (`/vendor/etc/acdbdata/MTP/*.acdb`, sent by Android's audio HAL through
libacdbloader) is **not** used: without it the ADSP runs its default (pass-through) topologies,
and Meta's speaker tuning lives in the CM7104 EQ anyway, which `holo-audio start` programs with
the values from Android's mixer paths.

## Mixer setup (from `/vendor/etc/mixer_paths_cm710x_pvt_revB.xml`)

Initial settings (applied by `holo-audio start`):

| control | value |
|---|---|
| `PRIM_MI2S_RX Format` / `PRIM_MI2S_TX Format` | `S24_3LE` |
| `PRIM_MI2S_RX Channels` / `PRIM_MI2S_TX Channels` | `Two` |
| `EQ Pre Gain` | 10 |
| `EQ Band 1..19` | 25 25 25 24 22 21 18 17 13 14 20 24 24 22 25 26 27 28 28 |

Routes and device paths (applied by the UCM profile, i.e. by PipeWire when it opens the card):

| Android path | controls |
|---|---|
| `deep-buffer-playback` | `PRI_MI2S_RX Audio Mixer MultiMedia1` = 1 (PCM 0 playback) |
| `audio-record` | `MultiMedia1 Mixer PRI_MI2S_TX` = 1 (PCM 0 capture) |
| `speaker` | `EQ Switch` 1, `Headphone Switch` 0 0, `Headphone Volume` 86 86, `Speaker Switch` 1 1 |
| `headphones` | `EQ Switch` 0, `Headphone Switch` 1 1, `Speaker Switch` 0 0 |
| `headset-mic` / `handset-mic` | `Mic Switch` 1 (`handset-mic-aec` adds `Mic Array Switch` 1) |

Other codec controls: `Headphone Volume` (DAC2 digital, 0..87 = -65.25..0 dB), `Speaker Volume`
and `MIC Volume` (0..31 = -17.25..+6 dB), `Playback From` (AIF1 / AMIC loopback), `EQ Band 0`.
Android never changes these at runtime: its volume is applied in software by AudioFlinger.

## UCM profile and PipeWire

`/usr/share/alsa/ucm2/Quest1/{Quest1,HiFi}.conf`, found by alsa-lib through
`conf.d/msm8998-cm710x_/msm8998-cm710x_.conf` (the card's driver field is the DT model truncated to
15 characters; `holo-audio start` adds a link if the driver string ever differs). One verb `HiFi`:

- `Speaker` and `Headphones` (conflicting) share PCM `hw:<card>,0`, so WirePlumber builds one
  sink with two ports; `Headphones` has `JackControl "Headphone Jack"` and a higher priority, so
  plugging either 3.5 mm jack switches to it and unplugging returns to the speakers.
- `Mic`: one source on the same PCM 0 (capture).

No hardware volume is declared, so PipeWire uses software volume on a fixed hardware level (the
same as Android); `pactl`/`wpctl set-volume`, Steam and SteamVR all control it.

Steam and SteamVR run as `steamos` with `XDG_RUNTIME_DIR=/run/user/1000`; `user@1000` lingers, so
`pipewire-pulse.socket` provides `/run/user/1000/pulse/native` at boot. The only card's sink and
source become the defaults. vrcompositor ("AUDIO: Initializing Pulse Audio") connects at start:
SteamVR must be restarted once after PipeWire first comes up.

## Verification

```
holo-audio status
sudo -u steamos XDG_RUNTIME_DIR=/run/user/1000 wpctl status
sudo -u steamos XDG_RUNTIME_DIR=/run/user/1000 wpctl set-volume @DEFAULT_AUDIO_SINK@ 0.2
sudo -u steamos XDG_RUNTIME_DIR=/run/user/1000 pw-play /tmp/tone.wav     # low-amplitude test tone
sudo -u steamos XDG_RUNTIME_DIR=/run/user/1000 pw-record --channels 2 /tmp/mic.wav   # then RMS, delete
```

## Volume buttons

`quest1-volkeys.service` runs `/usr/local/bin/quest1-volkeys` (Python, ~6 MB RSS) as `steamos`
(group `input`, `XDG_RUNTIME_DIR=/run/user/1000`). It finds the two key devices by name
(`gpio-keys` = KEY_VOLUMEUP, `qpnp_pon` = KEY_POWER + KEY_VOLUMEDOWN), reads them **without**
`EVIOCGRAB`, ignores every key except the two volume keys, and runs
`wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+/-` (volume up also unmutes). Holding a key
repeats after 0.4 s every 0.12 s. Step size: `QUEST1_VOLUME_STEP` (default `5%`).

The power key is left alone: systemd-logind handles it (both devices carry the `power-switch`
udev tag) and its default `HandlePowerKey=poweroff` is still in effect, i.e. a short press of
the power button currently powers the headset off. Sleep/power-menu handling belongs to the
power-button task (`logind.conf.d` `HandlePowerKey=`), not to this daemon.

## Booting the ADSP (needs the user's go-ahead)

### Sequence

Preconditions (all checked by `holo-audio start`, which aborts otherwise): `/run/fw/adsp.*` and
`CM710X.bin` readable, ADSP subsystem `restart_level` reads back `RELATED`. Then:

```
sync                                    # in case the worst case below happens
systemctl start holo-audio.service      # = holo-audio start: RELATED, echo 1 > /sys/kernel/boot_adsp/boot,
                                        #   wait for state ONLINE (<= 15 s) and the card (<= 15 s), mixer setup
holo-audio status
journalctl -k -b --no-pager | grep -E 'lpass|adsp|apr_tal|cm710x|sound-vs1|snd_card'
```

Only once that worked: `holo-audio enable` (the ADSP then boots at every boot from
`holo-audio.service`). The boot itself does not touch Steam, SteamVR or Monado.

### What Android does (bugreport kernel log, stock boot)

```
07:40:23.445 adsp-loader: adsp_loader_do: scheduling work to load ADSP fw      (init, late-fs)
07:40:23.518 subsys-pil-tz 17300000.qcom,lpass: adsp: loading from 0x89a00000 to 0x8b400000
07:40:23.739 subsys-pil-tz 17300000.qcom,lpass: adsp: Brought out of reset
07:40:23.750 ... Subsystem error monitoring/handling services are up / Power/Clock ready interrupt received
07:40:23.750 apr_tal_link_state_cb: edge[lpass] link state[0]
07:40:23.853 msm8998-asoc-snd 1711a000.sound-vs1: msm_init_wsa_dev ...           (APR children populated)
07:40:24.102 cm710x 8-002c: SPI Load Block 0..3 ...                             (CM710X.bin over SPI)
07:40:24.333 msm8998-asoc-snd 1711a000.sound-vs1: Sound card msm8998-cm710x_pvt_revB-snd_card registered
```

Android loads the same files (`adsp.mdt`, `b02`-`b06`, `b08`, `b09`, `b11`) from the same
modem_a partition, at the same reserved address (our kernel log reserves `pil_adsp_region` at
0x89a00000, 26 MiB), with the same kernel driver code (our kernel patch touches no PIL, SSR,
APR or sound file) and the same TrustZone. The native boot loads `venus`, `a540_zap` and the modem
through the same `subsys-pil-tz` / firmware_class path (`firmware_class.path=/run/fw`) already.

Differences on native Holo: the ADSP is booted later (minutes after boot instead of at late-fs),
after the modem, pd-mapper, qrtr-ns and tftp_server are up (on Android they start after it; they
are also up whenever Android restarts the ADSP), and without Android's audio HAL / ACDB (the HAL
only talks to the ADSP once a stream opens; without ACDB the ADSP uses its default topologies).

### What could go wrong, and how likely

Kernel behaviour (`drivers/soc/qcom/subsystem_restart.c`, `adsp-loader.c`, live DT/sysfs):

- **First boot fails** (firmware missing, TZ authentication refused, no "error ready" within
  10 s): `subsys_start()` returns an error, `adsp-loader` logs `Q6 image loading failed`, the
  ADSP stays off. No panic on this path. Result: no audio, nothing else changes. On the
  err-ready timeout the kernel calls the TZ shutdown of the ADSP (routine for this PAS
  subsystem; this is not the modem's MBA shutdown that hangs).
- **ADSP crashes after it came up** (watchdog bite / error fatal): with `restart_level`
  `RELATED` the SSR work shuts the ADSP down and reloads it. `max_restarts` is 0 (no crash-count
  panic), `enable_ramdumps` 0 (no dump wait). The kernel **panics** only if that shutdown or the
  reload fails, or if the ADSP crashes again during the restart: the DT `lpass` node has no
  `qcom,ignore-ssr-failure`. At `SYSTEM` level any ADSP crash would panic, hence the check.
- **Panic / watchdog reset** = the worst case: the headset reboots, the bootloader starts the
  default slot = stock Android (the native image is only `fastboot boot`ed). Recovery:
  `adb reboot bootloader`, `fastboot boot build/boot-native-holo.img`. The kernel log of the
  crashed boot survives in ramoops (`adb bugreport` -> "LAST KMSG"). Nothing is written to any
  partition by the ADSP boot; the only collateral is an unclean shutdown of holo.img/userdata
  (hence `sync` first; journald is volatile anyway).
- **ADSP up but no card** (e.g. a codec/SPI problem): harmless; the card registration and
  CM710X.bin download can be read in `journalctl -k`.

Likelihood: **low**. Booting the ADSP is something stock Android does on every boot through
exactly this code path, firmware and memory layout, and it takes ~0.3 s there. A reboot needs
the ADSP to crash after booting (no evidence it depends on anything we lack: its QMI/PDR peers
pd-mapper, qrtr-ns, tftp_server and the service locator are running, `audio_notifier` already
registered `PDR_ADSP`) *and* the SSR restart to fail. Unlike the modem, which hung the SoC when
it was restarted, the ADSP restart is the generic TZ path. Estimate: a few percent at most for a
reboot into Android, and no persistent damage.

### Success checks

- `holo-audio status`: `adsp: ONLINE, restart_level RELATED, crashes 0`, card 0
  `msm8998-cm710x_pvt_revB-snd_card`, mixer values readable.
- `journalctl -k`: the Android sequence above, including `cm710x 8-002c: SPI Load Block` and
  `Sound card ... registered`; a new input device `msm8998-cm710x_pvt_revB-snd_car Headphone Jack`.
- `runuser -u steamos -- env XDG_RUNTIME_DIR=/run/user/1000 wpctl status`: a sink and a source on
  the new card (instead of `Dummy Output`), ports Speaker/Headphones; if WirePlumber shows a
  "Pro Audio" / generic profile instead, the UCM profile was not found (check
  `alsaucm -c hw:0 list _verbs`).

### Follow-up once the card is up

1. Playback at low volume first (`wpctl set-volume @DEFAULT_AUDIO_SINK@ 0.2`, short sine via
   `pw-play`), speakers then a 3.5 mm jack (port switches on `Headphone Jack`); check
   `Headphone Volume` (86 = -0.75 dB on the speaker path; the headphone path keeps the codec value).
2. Mic: `pw-record --channels 2`, RMS of the samples, then delete the file.
3. `holo-audio enable`.
4. SteamVR: vrcompositor's `SteamVR Audio` stream follows the new default sink; if not, restart
   SteamVR through `q1restart.sh`. To make SteamVR pick the headset device explicitly (useful once
   other sinks exist), the driver can set `Prop_Audio_DefaultPlaybackDeviceId_String` /
   `Prop_Audio_DefaultRecordingDeviceId_String` (OpenVR 2300/2301) to the PipeWire node names
   shown by `pactl list short sinks/sources`.
5. Volume buttons with the real keys (the daemon is already running against `Dummy Output`).

## Status

Verified on the headset (2026-10-11): packages installed, PipeWire + pipewire-pulse running for
`steamos` (`pactl info`: "PulseAudio (on PipeWire 1.4.9)"), UCM profile parses (only `${CardId}`
unresolved without a card).

Verified 2026-10-30: ADSP subsystem `OFFLINING` (the initial zero state: never booted), `restart_level` `RELATED`,
codec I2C device `8-002c` bound to `cm710x`, firmware links in `/run/fw` resolve. Volume-button
daemon running; events injected into event0/event1 moved the default sink (Dummy Output) by
exactly 5 % per press, held keys repeat, capped at 100 %.

Not yet done (waiting for the go-ahead to boot the ADSP): card registration, CM710X.bin download,
speaker/headphone playback, mic levels, SteamVR/Steam on the real sink, the physical buttons.

Attempted 2026-11-01 (ADSP booted by the main session, `holo-audio start`): ADSP ONLINE (crashes 0), card 0
`msm8998-cm710x_pvt_revB-snd_card` registered, `Headphone Jack` input present, UCM verb `HiFi` found
(`alsaucm -c hw:0 list _verbs`), WirePlumber started its UCM profile (`_ucm0001.hw:msm8998cm710xpv`).
**But audio does not work yet and `holo-audio enable` was NOT run:**

- Within seconds of the card appearing, WirePlumber opened/probed dozens of the card's front-end PCMs
  (VoIP, ULL, SLIMBUS_0 Hostless, AFE proxy, ...). The kernel log fills with `q6asm_audio_client_buf_alloc_contiguous:
  buffer already allocated`, `__q6asm_cmd: DSP returned error[ADSP_EFAILED] opcode 68557`, then
  `afe_cmd_memory_map: config cmd failed [ADSP_ENEEDMORE]`, `fail to map memory to DSP`, `msm-pcm-afe hw params failed: -61`,
  and a kernel oops in `msm_afe_hw_params` (`__memset` on an unmapped address, `snd_pcm_hw_params` ioctl) that killed
  wireplumber (zombie, pid 1441). No ADSP crash/SSR; the kernel did not panic. pipewire/pipewire-pulse keep running
  but have no session manager (`wpctl` hangs).
- After that, a direct `aplay -D hw:0,0` (440 Hz, -28 dBFS) fails: `afe_set_lpass_clock_v2: afe_set_lpass_clk_cfg_v2 failed -61`
  -> `msm_mi2s_set_sclk ... PRI_MI2S_RX startup failed -61` -> `aplay: audio open error: No data available`.
  The AFE is either wedged by the probe flood or needs more than the default ADSP state (no ACDB / AFE calibration).
  To tell the two apart the ADSP needs a clean boot (reboot of the headset) and a first test with only
  `aplay -D hw:0,0` **before** WirePlumber ever touches the card.
- Next steps: (1) reboot, `holo-audio start`, stop wireplumber first (or mask it) and try `aplay`; if that plays,
  the problem is WirePlumber's probing: restrict it to PCM 0 (WirePlumber rule disabling the ACP/pro-audio probing, or a
  fixed `api.alsa.pcm.sink` adapter on `hw:0,0` in a pipewire.conf.d drop-in, with the card's `device.disabled = true`);
  (2) if `aplay` still fails with -61 on the lpass clock, the AFE needs what Android's HAL sends first (ACDB load,
  AFE port config / `AFE_PARAM_ID_LPASS_CLK_CONFIG`, possibly `q6afe` init through `libacdbloader`).
- State left: Speaker/Headphone/Mic switches off, ADSP running, `holo-audio.service` not enabled.

### 2026-11-01: WirePlumber no longer drives the card

PipeWire 1.4.9's ACP has no option to skip the Pro Audio probe that oopsed the AFE driver, so
`holo-audio install|ucm` now writes `/etc/wireplumber/wireplumber.conf.d/50-quest1-audio.conf`
(`device.disabled = true` for the ALSA card) and `/etc/pipewire/pipewire.conf.d/50-quest1-audio.conf`
(fixed nodes `quest1-output` and `quest1-mic` on hw:0,0, 48 kHz S16LE). `holo-audio start` applies the
UCM routing itself (`holo-audio output speaker|headphones`). Not yet tested: next boot,
`holo-audio start`, then restart pipewire/wireplumber for steamos, play a short low-level tone, and
only then `holo-audio enable`.


## 2026-11-08: the output never stops

The crackle came and went, and a click was heard at each Steam start. PipeWire never saw an xrun, and the
ALSA ring never ran empty (the 2026-11-03 capture: the fill level stays at 1-2 periods of 1024). But the
output PCM was closed whenever nothing played: each sound after a silence (Steam's UI clicks) opened it again,
and every open rebuilds the whole chain in the ADSP (ASM session, ADM/COPP, AFE port, MI2S clocks) and the
codec path, without calibration data (`send_afe_cal_type cal_block not found`, `q6asm_send_cal: cal_block is
NULL` at each open). The `quest1-output` node is now always running (`node.always-process = true`,
`session.suspend-timeout-seconds = 0`, `node.pause-on-idle = false`): the PCM stays open and plays silence
between sounds (PipeWire ~0 % CPU).

Since 2026-12-23 it is closed while the headset sleeps: it kept the audio DSP, and with it the whole SoC, awake (docs/sleep.md).

## 2026-11-08 (night): Steam's sounds starved of CPU; the ADSP's receive thread at FIFO 1

The user still heard crackles while Steam worked. Two threads on the way of a sound waited for a CPU:

- **Steam's audio thread.** Chromium makes its "Realtime AudioW" thread SCHED_RR 8 itself when RLIMIT_RTPRIO allows it
  (desktops grant it through rtkit); steam.service had LimitRTPRIO=0, so it stayed a normal thread. Six minutes after
  boot, the headset barely loaded, it had waited 0.99 s for a CPU against 0.29 s of running (`/proc/<pid>/task/<tid>/
  schedstat`), up to 24 ms at once (`sched`, wait_max). With the load of a Steam page being used, its stream ran dry:
  short gaps, the crackle the user recorded on Steam's clicks (2026-11-03), which PipeWire does not count as an xrun.
  steam.service now has `LimitRTPRIO=10` (device/holo-steam-session.sh): the thread is RR 8, below Meta's tracking,
  SteamVR and Monado (48 and up). Games started by Steam inherit the limit, as rtkit would allow them.
- **The ADSP's messages** (q6asm "write done", which ends a period: PipeWire waits for it) arrive in the LPASS glink
  receive kernel thread (`lpass_smem_glin`), which the kernel makes SCHED_FIFO 1, below every other real-time thread
  here. `holo-audio start` now makes it FIFO 87, just below PipeWire's data loop (88); it works < 1 ms at a time.

## 2026-11-09: the ADSP fed one period at a time (mmap); the output now writes

The crackle came back after a reboot (the headset's installed `holo-audio` lacked the FIFO 87 line above; the repo
had it) and stayed once that was fixed: only while a sound played, never on silence, with or without a Remote Play
stream, while the stream's own sound (taken from Steam) was clean on the PC. PipeWire saw no xrun, its data thread
no page fault, the ALSA ring never ran dry (fill 1-2 periods of 1024), and the sink monitor carried clean samples.

The cause is in the msm PCM driver (`sound/soc/msm/qdsp6v2/msm-pcm-q6-v2.c`): with mmap access it hands the ADSP one
period, and the next one only from the handler of the ADSP's `ASM_DATA_EVENT_WRITE_DONE_V2` for the last, so the
ADSP never holds more than that one period and any delay on the round trip (ADSP -> glink -> kernel thread -> APR ->
ADSP) leaves it without data: a gap, inaudible on silence. With read/write access every period PipeWire writes is
sent to the ADSP at once (`msm_pcm_playback_copy`), so it holds what is buffered. The sink has
`api.alsa.disable-mmap = true` (device/holo-audio.sh); the PCM's access is then RW_INTERLEAVED. The user heard no
crackle afterwards, a stream running or not (2026-11-09), nor since (2026-11-12): fixed. The click at each Steam start
is still there (docs/todo.md).

Restarting PipeWire cuts Steam's audio until Steam restarts (it does not reconnect to the PulseAudio server).

## 2026-11-16: echo cancellation and noise suppression

The user: the built-in microphone picks up everything, the speakers' sound and the fan's noise.
`holo-audio install|ucm` now also writes `/etc/pipewire/pipewire.conf.d/51-quest1-mic-aec.conf`: PipeWire 1.4.9's
`libpipewire-module-echo-cancel` with the WebRTC backend (`spa-0.2/aec/libspa-aec-webrtc`, both installed already).

- **Topology.** `monitor.mode = true`: the module creates no sink; it captures `quest1-mic` and takes
  `quest1-output`'s monitor as the echo reference (checked with `pw-link -l`), so game audio still goes straight to
  `quest1-output`, no latency added. It offers the source `quest1-mic-aec` ("Microphone (echo cancelled)"), 1 channel
  since 2026-11-30 (stereo before: see the end of this page),
  `priority.session = 2200` (above `quest1-mic`'s 2100). The capture side is `node.passive`: nothing runs until an
  application records from it.
- **Settings.** WebRTC echo canceller and noise suppression (default on); AGC (`webrtc.gain_control`) off.
- **Default source.** WirePlumber keeps the last default it was given (`~/.local/state/wireplumber/default-nodes`,
  `default.configured.audio.source`) and prefers it to priorities: on the headset it was `quest1-mic`, so with the
  module loaded at runtime the default stayed the raw mic. `holo-audio` rewrites that line to `quest1-mic-aec` (works
  while WirePlumber is stopped, i.e. at image build; a fresh image has no such file and the priority decides).
- **Measured live** (module loaded in a separate `pw-cli -m` process, PipeWire not restarted; unloaded afterwards, the
  running system is as before). The source exists, records frames (3-5 s capture, RMS ~125 on 16-bit, nothing
  played; the recording was deleted on the headset). CPU: with nothing recording, 0 (PipeWire ~1.1 % of a core, as
  before); while an application records from the processed source, about 15 % of one core (13-17 % over 10 s runs,
  1.5 % of it PipeWire's own process, the rest the module's data loop) with or without AGC, extended filter and noise
  suppression: the echo canceller itself dominates. Only while the mic is used (Steam voice chat, a recording).
- **Not tested here** (no test sound may be played without the user): how well the echo is removed, and what the noise
  suppression does to the voice.
- **To judge by ear:** echo of the speakers in a recording or a voice call; fan noise; voice quality; if too quiet,
  `webrtc.gain_control = true` in the drop-in. The default switch to the new source takes effect at the next
  PipeWire/WirePlumber restart (rerun `holo-audio install`, or `wpctl set-default` its id once).

## 2026-11-16 (evening): an application opening the card's other PCMs broke the microphone

The user installed Audacity (a Flatpak, the user's own app) and found no working microphone in it, 30+ audio devices
listed, then no microphone anywhere (Steam Link VR included), and the sound lower-pitched. The kernel log of that boot
(captured to the PC): at 19:21:55 Audacity's PortAudio opened the card's PCMs one by one to list them (`msm_pcm_open`
on MultiMedia, hostless and proxy ports), the ADSP answered `ADSP_EFAILED` (ASM), `ADSP_EBADPARAM` (AFE memory unmap),
and from 19:23 every capture start failed: `__afe_port_start: AFE enable for port 0x1001 failed -61` (PRI_MI2S_TX,
the microphone's port), `ADSP_ENEEDMORE`, `q6asm_open_read failed`. Both `quest1-mic` and `quest1-mic-aec` then gave
pure silence (RMS 0) until the next boot, and PipeWire was seen blocked in `afe_apr_send_pkt`. The card has ~40 PCMs
(MultiMedia2..25, hostless, AFE proxy, Listen, compress offload) and nothing here uses any but hw:0,0 (MultiMedia1,
PipeWire's sink and source).

`holo-audio install|ucm` now writes `/etc/udev/rules.d/72-quest1-sound.rules`: every PCM of card 0 other than
`pcmC0D0*`, and the compress devices, are root's only (mode 0600, no `uaccess`). An application then sees only
hw:0,0 (held by PipeWire) and PipeWire's own devices (ALSA's default, PulseAudio). Checked on the headset: `arecord -D
hw:0,1` as steamos gets "Permission denied"; PipeWire's output stays RUNNING and the microphone records (RMS ~24 in a
quiet room, nothing played). The lower pitch the user heard came in the same incident; after the reboot both PCMs and
PipeWire run at 48 kHz (`hw_params`, `clock.rate`), and the MI2S ports' rate controls read `KHZ_48`: to confirm by ear.

## 2026-11-17: the microphone crackled, was too quiet, and lost the voice under the speakers

Confirmed by the user the same day, worn in VRChat: speakers and microphone fine; only the microphone's latency in
Steam Link VR is left (docs/todo.md).

The user, after the evening's fix: the microphone works with its noise suppression, but it crackles, it is far too
quiet, and the voice "disappears" whenever the speakers play (the same as on Meta's OS, which has one microphone too);
it also feels ~500 ms late in Steam Link VR.

- **Crackle: the echo canceller dropped samples every cycle.** WebRTC (`libspa-aec-webrtc`, PipeWire 1.4.9) works in
  blocks of 480 samples (its latency is fixed at 480/48000); the graph ran at the output's period, 1024. Each cycle
  the module turned two blocks (960) into output and its capture and reference ring buffers overflowed by the rest:
  `capture ringbuffer xrun ... dropping 256` (64 samples, 1.3 ms of voice) at every cycle in a debug log
  (`pw-metadata -n settings 0 log.level 4` for 2 s), and the processed source counted ~3 xruns a second. A voice cut
  every 21 ms crackles, and an echo canceller fed a signal with holes cannot model the echo, so its suppressor takes
  everything away while the speakers play.
- **And the capture resynced at every cycle.** The output and the microphone are two PCMs of one codec, on one clock,
  but PipeWire names each ALSA clock by direction (`api.alsa.p-0`, `api.alsa.c-0`), so it rate-matched the capture
  to the output. The capture pointer only moves by whole periods, so the delay it saw jumped by a period and it
  resynced (`hw:0,0c: follower delay:234 target:1058 thr:1024 resample:1, resync`, ~28 a second, logged since boot).
- **Fix** (`holo-audio.sh`, 50-quest1-audio.conf and 51-quest1-mic-aec.conf): output and microphone periods of 960
  (20 ms; the period is the graph's quantum), the echo canceller's `node.latency` 960/48000, and one
  `clock.name = "api.alsa.0"` on both nodes (no rate matching: the same clock). Tested by restarting PipeWire with
  each candidate and recording the processed source for 16 s (levels computed in memory, nothing kept), counting the
  nodes' errors and a 3 s debug log:

  | output / mic period, extra | resyncs (3 s) | ring xruns (3 s) | errors (7 s) |
  |---|---|---|---|
  | 1024 / 1024 (before) | 150 | 298 | echo canceller +22 |
  | 960 / 960 | 163 | 0 | 0 |
  | 960 / 240 x16 | 157 | 0 | mic +373 |
  | 960 / 960, capture headroom 480 or 960 | 2 in 6 of 11 runs, ~160 in the others | 0 | 0 |
  | 960 / 960, one clock name | 2 (the start) in 10 of 10 runs | 0 | 0 |

  With a Steam Link VR session running (vrlink records the processed source and plays the PC's sound): quantum 960
  everywhere, no resync and no new error in a minute. The output's sound is unchanged in kind (same period interrupts
  and writes, 20 ms periods instead of 21.3): the user to confirm by ear.
- **Too quiet: the codec's microphone gain was -15.75 dB.** `MIC Volume` (0..31 = -17.25..+6 dB) sat at its default,
  2. `holo-audio start` now sets 23 (0 dB): the fan's noise reads -42 dBFS (raw, RMS 251 of 32767, peaks ~1100;
  was RMS 43), a voice has ample headroom. The processed source's noise floor after suppression: RMS ~28.
- **Not settable here:** WebRTC's options in this plugin are `webrtc.high_pass_filter`, `noise_suppression`,
  `voice_detection`, `transient_suppression`, `mobile_mode` and `gain_control`; `extended_filter` (set before) does not
  exist and was dropped. There is no knob for the suppressor's strength during double talk: with the holes gone it
  should model the echo and leave more of the voice; the user to judge.
- **Latency:** the capture side now holds ~20-40 ms (one or two periods); the ~500 ms felt is not on the headset's
  audio path (vrlink's own buffers and the PC's: docs/todo.md).

## Notes moved from the to-do list (2026-11-08): Audio

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- Audio randomly turns crackly for a while, then recovers by itself, sometimes stays stuck crackly
  (user, 2026-11-02/03). PipeWire sees no xrun at all (pw-top ERR 0, logged every 2 s for 20 min):
  not the graph. Seen with memory pressure (kswapd 50 %, swappiness raised to 100). Capture:
  `q1-audioring` (runtime unit on the headset) keeps the last 90 s of the sink monitor and the ALSA
  status every 20 ms; `systemctl kill -s USR1 q1-audioring` dumps them to /root/audioring-<time>/
  when the user hears it. Clean monitor + crackle = below PipeWire (ADSP, codec).
  Capture 2026-11-03 18:07 in `/root/audioring-180736/` (crackle during and after a SteamVR crash
  loop: load 10-13, kswapd ~46 %, 0.7 GB available; `extra-state.txt` has vmstat and top). Fix later.

- 2026-11-03 22:30: the user recorded the Steam click sound crackling (phone recording, kept on the PC in
  Downloads/Mobile Devices, not in the repo): bursts of short high-frequency spikes on the clicks.
- 2026-11-05: crackling still there, coming and going (user). Memory pressure is constant now (see
  Performance): check the link with it first.
- A short click is heard each time Steam starts, even with the startup movie silenced (user, 2026-11-05:
  "we're not supposed to hear that"). Find its source: the audio device being opened (pop), or a Steam UI sound.

## 2026-11-17: Meta's charging sound

`device/holo-chargesound.sh` installs `q1-chargesound`, run by a udev rule on the power supplies' change events (nothing
stays running for it; `quest1-chargesound.service` only records the state at boot). When the charger input
(`power_supply/usb` or `dc`, `online`) goes from 0 to 1 it plays Meta's own `ChargingStarted.ogg` with `pw-play` as
`steamos` (default sink, so the system volume applies; works with or without SteamVR). Plugged at boot is silent, it
plays as soon as the charger's first event arrives (~0.1 s after the plug), sounds are at least 3 s apart (a bouncing
connector; 15 s was too long for the user). Since 2026-12-16 it also plays while the headset sleeps, as Horizon OS
does (docs/sleep.md): the plug wakes the kernel, quest1-standby keeps PipeWire, WirePlumber and the session bus
unfrozen, and `q1-chargesound` holds a kernel wake lock (`/sys/power/wake_lock`) while the sound plays.

- The file is never in the repository or its output: it is read in place from Meta's system partition
  (`/system/product/media/audio/ui/ChargingStarted.ogg`, mounted read-only by `holo-android-blobs`). The installer drops
  `./system/product` from Meta's public OTA (`installer/meta-exclude.txt`) but `sources.json` (`meta_ota.keep`) keeps this one file.
- Setting: "Play a sound when the charger is plugged in" on the "Oculus Quest" SteamVR settings page
  (`/settings/driver_quest1/chargeSound`, on when absent). The service reads it from `steamvr.vrsettings`.

## 2026-11-30: the echo canceller ran on two copies of the microphone

`pw-top` during a Steam Link VR stream showed `quest1-mic-aec-capture` and `quest1-mic-aec` in 2 channels (F32P 2),
fed by the mono `quest1-mic`. The echo-cancel module gives every stream its own default layout (stereo) unless a
stream's props say otherwise, so WebRTC cancelled the echo and suppressed the noise twice on the same signal. vrlink
reads the microphone in mono. `capture.props` and `source.props` now carry `audio.channels = 1`,
`audio.position = [ MONO ]`, and the echo reference (the output's monitor) stays stereo.

Measured on the headset, something recording from `quest1-mic-aec` (pw-record to /dev/null, nothing kept), CPU of the
user's PipeWire from `/proc` over 8 s: 40-41 % of a core in stereo, 30.3-30.8 % in mono (three runs). With nothing
recording, PipeWire stays at ~2 %. vrlink opens the microphone whenever the PC records "Steam Link Microphone"
(docs/streaming.md), so this applies during those streams. Not judged by ear: the
signal is the same (the second channel was a copy), so the echo removal should be unchanged.

Restarting the user's PipeWire for that test left Steam silent (user, the same evening). Steam's sounds come from
its browser's audio service (a `steamwebhelper --utility-sub-type=audio.mojom.AudioService`), and Chromium's
PulseAudio backend does not reconnect once its server goes away: that process was no longer among `pactl list
clients`, while vrserver, vrcompositor and the vrwebhelpers had reconnected. `systemctl restart steam` brought it
back. **After restarting PipeWire, restart Steam too.**

## 2026-12-03: the 3.5 mm jacks switch the output again

User, after a PCVR session: "neither jack works, whatever I plug, nothing happens". Since 2026-11-01 WirePlumber no
longer drives the card (the fixed `quest1-output` node), so its `JackControl` switching was gone and only
`holo-audio output headphones` moved the sound to the jacks. Detection itself worked: the two detect interrupts
(`Left/Right headphone detection`, msmgpio 43 and 44) counted the plugs, and the machine driver reports either jack
as `SW_HEADPHONE_INSERT` on its `... Headphone Jack` input device (and the ALSA `Headphone Jack` control).

`quest1-jack` (installed by `holo-audio install`, or `holo-audio jack` alone) reads that input device, takes the
current state at its start (EVIOCGSW) and runs `holo-audio output headphones|speaker` on each change. Checked: a plug
in the right jack at 01:23:49 gave `Headphone Switch` on, `Speaker Switch` off, and the user heard the sound in it.
Stream audio goes through the same `quest1-output`, so it follows.

Both jacks carry the same stereo pair: measured the same night with headphones in the right jack and the left jack
into a PC's line input, a left-only 440 Hz tone at -20 dBFS came at -29 dB on the line input's left channel and below
-90 dB on its right, a right-only 880 Hz tone the other way round. The jacks are wired in parallel to the codec's one
headphone output (DAC2 L/R), so the two cannot get different signals; Meta's two earbuds (one per jack) take their
own channel from that stereo pair by their wiring (Android's audio HAL has no two-jack logic either). Nothing to
switch per jack: the kernel reporting both jacks as one (`msm_cm710x_jack_status_check`) is all that is needed.

## 2026-12-05: the echo canceller runs only while the microphone is recorded

Measuring what a click in Steam's VR UI costs (docs/performance.md, 2026-12-05), PipeWire's data thread took 0.5-0.8 s
of a big core per click, 68-70 % of it in WebRTC (`perf`: `MatchedFilterCore_NEON`, `SincResampler`, ...), with
nothing recording the microphone. `node.passive` on the module's capture and reference does not stop it: a passive
link does not start its peer, but it runs whenever that peer runs for someone else, and `quest1-output` runs whenever
anything plays. In monitor mode the module runs the canceller as soon as both streams bring data, and has no switch to
wait for a consumer (PipeWire 1.4.9, `module-echo-cancel.c`). So every Steam click sound, and a game's sound for a
whole Steam Link VR stream while the PC records nothing, paid for it. Unlinking the microphone did not stop it;
unlinking the reference did: 769 -> 117 ms of the data thread for the same click.

`quest1-aecgate` (`holo-audio aecgate`, also run by `holo-audio install`) watches the links (`pw-link -l -m`) and
keeps the reference (`quest1-output:monitor_*` -> `echo-cancel-sink:input_*`) linked only while something records
`quest1-mic-aec`. Without its reference the module outputs nothing, so the gate links it back when it stops
(SIGTERM). WirePlumber links the reference once, when the module starts, and did not relink it afterwards. Checked:
a click 113 ms of the data thread (was 769); `pw-record` of `quest1-mic-aec` linked the reference within the same
second, got the room (fan) at the same levels as with the reference always linked (rms 60-330 per 0.25 s in both),
and the reference went away when it stopped; stopping the gate relinked it. The first 0.25 s of each recording holds
a 28k peak with and without the gate (seen before it, not looked into). The canceller now starts from scratch at each
recording (it used to as well when nothing had played): the user to check by ear that Steam voice or a Steam Link VR
mic does not echo for its first second while the speakers play.

## 2026-12-08: the voice cut while the speakers play: noise and transient suppression off

User (2026-12-06): "if there is sound in the speakers, other people talking included, I become completely inaudible".
Measured with a worn recording (the headset on the user's head, speakers at 100 %): 60 s of a test file (3 s silence,
30 s of speech, 8 s silence, 15 s of speech over pink noise, 4 s silence) played while the user talked the whole time,
`quest1-mic` (raw) and `quest1-output`'s monitor (the reference) recorded together; then run offline through WebRTC's
audio processing (the library PipeWire's module uses, a test tool in C++ on the headset, `MIC REF OUT key=value`),
configuration by configuration. Kept on the headset and the PC only for the analysis, then deleted.

- **Levels.** The voice ~-10 dBFS RMS; the echo of the speakers at the mic ~-40 dBFS while the test plays (the
  quietest 20 ms frames between words: -47 dBFS with nothing playing, -40 with the speakers playing), the fan
  ~-42 dBFS. The echo is ~30 dB under the voice: too weak to be found coherent with the reference under the voice.
- **What cuts the voice** (share of the 20 ms frames where the user talks with the output more than 6 dB under the
  input; over the speech played / with nothing playing):

  | configuration | over the speech | alone | left in the pauses while it plays |
  | --- | --- | --- | --- |
  | nothing (raw) | 0 % | 0 % | -39.5 dBFS |
  | the module's defaults until now (AEC3, noise suppression high) | 21 % | 12 % | -54 |
  | the same with transient suppression (on by default in the plugin: its source, PipeWire 1.4.9; so the setting until now) | 28 % | 20 % | -49 |
  | AEC3 alone (no noise, no transient suppression) | 8 % | 0.3 % | -41 |
  | AEC3 with noise suppression low | 17 % | 9 % | -47 |

  On a simulation with the measured levels (voice -12, echo -40, fan -42 dBFS; the voice silent part of the time)
  AEC3 alone leaves the echo mixed with the fan's noise at the noise's level: at these levels the noise, not the
  echo, is what the suppression removed.
- **Changed:** `webrtc.noise_suppression = false` and `webrtc.transient_suppression = false` in
  `51-quest1-mic-aec.conf` (`device/holo-audio.sh`); the echo canceller stays. The user's priority: the voice
  perfectly clear, a very faint echo acceptable. The fan's noise is now heard in the pauses, ~30 dB under the voice.
  Installed on the development headset (PipeWire and Steam restarted, Steam's and SteamVR's audio clients back).
  Not yet judged by ear.
- **The voice clips.** The raw microphone flat-tops at 0.86 of full scale: 68,000 samples (1.4 s of 62 s) at the
  same value, the codec's `MIC Volume` at 0 dB (23 of 31; it is the codec's STO2 ADC digital volume). Where it
  clips (the ADC or a later stage) decides whether lowering `MIC Volume` helps; to try with a voice, a few steps
  lower, in the next worn test.
- **Still possible** (a canceller of our own, a SPA plugin, since this one has no tuning knob): AEC3's suppressor
  made more transparent for double talk (its near-end tuning and dominant near-end detection: 8 % -> 5 % here), and a
  gentle gate on the fan's noise between words instead of WebRTC's noise suppression.

**Heard (2026-12-08, evening):** "either the echo at full level, or the noise reduction / echo cancellation destroys
my voice and I become inaudible". Then an echo-only recording (the same test file, nobody talking, headset on the
desk, speakers at 100 %; deleted after the analysis):

- The echo reaches the mic ~-27 dBFS RMS while the test speaks at -20 (the room -49 dBFS). Its delay from the
  output's monitor to the mic: 115 ms, then 135 ms from 25 s on: a jump of exactly one 20 ms quantum between the two
  recorders (the output and the microphone are separate drivers in PipeWire, `quest1-output` and `quest1-mic`).
  Within each 2 s window a 64 ms filter removes 17-21 dB of it: the path is linear, the speakers do not distort it.
- Offline, AEC3 (no noise or transient suppression, as installed) takes it to -52 dBFS while the test speaks, the
  room's level, through the jump too.
- Live, the module's own output (`quest1-mic-aec`, recorded with the raw mic and the monitor during a second
  playback; `quest1-aecgate` linked the reference as soon as it was recorded) is the same: -50 to -63 dBFS while the
  test speaks against -25 to -30 at the raw mic, within a second of the start. So the echo alone is cancelled live.
- What the user heard was a different case: talking the whole time from the first second over the playback. AEC3's
  linear filter learns the echo path while the far end plays alone; under continuous double talk from the start it
  had nothing to learn from, and its suppressor lets the near end through when the voice dominates, echo included.
  To judge by ear: the speakers playing a few seconds first, then talking with pauses, as in a game or a call.

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- Audio: a click at each Steam start (user, 2026-11-12: still there; the crackle is gone). The output no longer
  closes between sounds (docs/audio.md), so find what Steam does at its start: a sound of its own, or a stream it
  opens and closes.

**Worn test (2026-12-09).** 30 s of the test speech on the speakers, the user talking with pauses; the raw mic, the
module's output and the output's monitor recorded together (deleted after the analysis):

- The echo canceller: in the user's pauses while the test speaks, the raw mic reads -26..-28 dBFS (the echo) and the
  module's output -49..-50 (the room's level). While the user talks the output keeps the voice's level.
- The voice: -10..-16 dBFS RMS on loud words, and the raw mic piles up at 0.85-0.87 of full scale (750 samples in
  that 1 % band against ~300 per band below it, a few overshoots above): a soft ceiling, not a hard clip. The module's
  output then went over full scale on those words (228 samples at 0.99 or more in 30 s).
- **Changed:** `MIC Volume` 23 -> 17 (0 -> -4.5 dB, `device/holo-audio.sh`; it is a digital volume, the codec has no
  analog gain control exposed). A second loud-voice recording at 17 (no playback) peaked at 0.43 with no pile-up at
  0.51, where the ceiling would sit if it came before this volume; the voice in it was quieter, so this is not yet
  proof. To judge by ear in a call.

User, in a voice call with sound playing (2026-12-09): "really good, only the fan's small noise" (the fan: next
section).

## 2026-12-12: the fan's noise taken out of the microphone

User: "for the microphone, just try to cancel the fan's sound: it is heard, and it keeps the headset's microphone
active all the time in games". The fan reaches the raw microphone at -44.7 dBFS, steady (+-1 dB over 25 s),
broadband, most of it under 800 Hz, no tones (25 s recorded on the headset with nobody talking, analysed there and
deleted). Voice activity detection in games and voice chats took it for speech.

WebRTC's noise suppressor was already ruled out (2026-12-08: it cut 9-21 % of the voice's 20 ms frames by over
6 dB). A plugin of our own instead, `src/q1denoise/quest1_denoise.c` (LADSPA, no dependency: Holo has no ladspa.h,
the ABI is declared in the file), run by PipeWire's filter-chain after the echo canceller:

- short-time spectral filter, 512-sample frames half overlapping, square-root Hann windows: a gain of 1 gives the
  input back exactly, 512 samples (10.7 ms) late (checked with an impulse);
- the noise's spectrum learnt continuously with the speech presence probability estimator (Gerkmann and Hendriks), so
  it follows the fan's speed; Wiener gain on the decision-directed a priori SNR;
- the gain never under a floor: 18 dB of reduction between words (the `reduction` port), only 3 dB while someone
  talks and for 150 ms after (a frame 8 dB over the noise between 150 Hz and 4 kHz). Without that second floor the
  voice's weak frequencies went with the fan's (6.4 % of a voice's frames cut by over 6 dB); a 6 dB speech threshold
  let the fan's own swells pass as speech (3.7 % of fan-only frames over -52 dBFS), 8 dB does not.

Offline (an x86 harness that includes the plugin; speech from a test file mixed with the fan recorded on the
headset): the pauses -45 -> -62 dBFS, 0.3 % of fan-only frames over -52 dBFS; the voice: 0.2 % of the frames of a
loud voice cut by over 6 dB, 0.7 % for a quiet voice (-28 dBFS).

**Installed** (`holo-audio.sh denoise`, built by `tools/build-native.sh` into `/usr/local/lib/ladspa`):
`52-quest1-mic-denoise.conf`, a filter-chain whose capture (`quest1-mic-dn-capture`, passive) reads `quest1-mic-aec`
and whose output `quest1-mic-clean` is the default microphone (priority 2300 over the echo canceller's 2200; the
remembered default in WirePlumber's `default-nodes` is moved to it). `quest1-aecgate` counts the filter's consumers
as the echo canceller's, and ignores the filter's own capture: nothing runs while nothing records.

Checked on the development headset (PipeWire then Steam restarted; Steam's and SteamVR's audio clients back):

- idle: every microphone node suspended, the echo reference unlinked;
- 22 s recorded from both `quest1-mic-aec` and `quest1-mic-clean` at once, nobody talking: the echo canceller's
  output at -44.8 dBFS median (p99 -41.0, 100 % of the 10 ms frames over -52 dBFS), the filter's at -62.7 (p99
  -57.9, max -51.8, 0 % over -52). The echo reference was linked while it recorded and unlinked after;
- cost: `pw-top` gives the filter 1.5 ms of a 20 ms quantum (0.08) against the echo canceller's 5.9 ms, only while
  something records.

Not yet checked: the voice live, by ear (the user, in a call or a game).

## 2026-12-13: the echo at full volume is mostly not linear

User, worn in VRChat over Steam Link VR: "the spawn sound of my avatar was heard entirely in the microphone"; they
use the speakers at 100 %, so the echo canceller must work there. Measured on the table (a 3 s music-like test
signal, `aectest.py gen`, played 0.2 s after the microphone was opened; levels per 250 ms; recordings deleted after):

- 60 %: the echo at the raw microphone -27..-34 dBFS; after the canceller mostly -55..-66, with bursts of -28 and -32
  (cold start). With the canceller kept running 60 s before (a hold tried that day, reverted): no better (bursts of
  -23..-36), since it only learns while something plays.
- 100 %: the echo at the raw microphone -14..-22 dBFS (a voice's level); the canceller's output -18..-29, the default
  microphone (after the fan filter) -17..-48: 5-10 dB removed.
- The coherence between the speakers' signal (the sink's monitor, recorded with `pw-record -P '{ stream.capture.sink
  = true }' --target quest1-output`; `--target quest1-output.monitor` records the default microphone instead) and the
  raw microphone at 100 %: even a perfect linear canceller would remove ~9 dB (100-1200 Hz 9-15 dB, above 1.2 kHz
  under 1 dB). So most of the echo at that volume is not a linear copy of what was sent: the speakers' distortion,
  or the CM7104's own processing (Meta's tuning: EQ, maybe a limiter), after the point the reference is taken.
- Meta Horizon OS (read in `/vendor/etc`): its software effects "aec" and "ns" are stubs (`libstubvoiceprocessing.so`),
  `ro.vendor.audio.sdk.fluencetype=none`; the echo is handled in the ADSP, with the speaker path routed back as the
  echo reference (`AUDIO_REF_EC_UL1 MUX` = `SLIM_RX`, mixer path "echo-reference") and Meta's ACDB calibration, which
  we do not load (above).

Open (docs/todo.md): a residual echo suppressor that handles this (our filter, or the ADSP's as on Horizon OS).

## 2026-12-14: the voice clipped in the echo canceller's output; the microphone's gain at -9 dB

User, worn in VRChat over Steam Link VR, talking: "make a few recordings to isolate my voice better". Recorded on the
headset while they played (the raw microphone, the speakers' signal, the echo canceller's output and `quest1-mic-clean`
together, 2-3 min each, analysed on the PC and deleted):

- `MIC Volume` was at 23 (0 dB), not 17: the copy of the script installed in `/usr/local/sbin/holo-audio` predated
  the 2026-12-09 change, which had only been applied by hand and went at the next boot. The full script is installed
  again.
- At 0 dB the voice read -14 dBFS RMS (median of the voiced 20 ms frames) and flattened at 0.86 of full scale on loud
  words; the echo canceller's output overshoots those flattened peaks by up to x1.16 and went over full scale: 243
  clipped samples a second (0.99 of full scale or more), heard by the others as a distorted voice.
- At 17 (-4.5 dB): 54 a second. At 11 (-9 dB): 1.7 a second, the voice at -20.5 dBFS RMS, the raw microphone's peak
  0.90. **Changed:** `MIC Volume` 11 (`device/holo-audio.sh`).
- The voice through the chain at 11, frames aligned between the recordings, the speakers quiet: 4.7 % of the voice's
  frames lowered by more than 6 dB in `quest1-mic-clean` (12.2 % at 0 dB, where clipping counted), median 0.4 dB.
  The echo (speakers playing, the user quiet) went from -40 dBFS at the raw microphone to -72 (median) in
  `quest1-mic-clean`, with a p90 of -35: the loud, non-linear echo of 2026-12-13 is still what is left.
- The recordings' relative delay moved by whole quanta (960 samples) a few times in 3 minutes: one of the recorders
  or the chain skipped a quantum. Not followed further yet.

User, worn in VRChat at -9 dB with the fan filter (2026-12-14): "the microphone is good enough now, it is correct".

## 2026-12-15: worn at full volume

The user judged the echo at 100 % speaker volume fixed, with the voice still clear (issue #20 closed).

Asked next (issue #85): two toggles, off by default, to mute the microphone and the sound when the headset is taken
off.

## 2026-12-15: muting when the headset is taken off

Two settings on the "Oculus Quest" page of SteamVR's settings, both off by default (the stock behaviour keeps both on):
"Mute the microphone when the headset is taken off" (`/settings/driver_quest1/muteMicUnworn`) and "Mute the sound when
the headset is taken off" (`muteSoundUnworn`). They are not in the quick menu tab: that tab is for actions, settings
belong to the settings page (user).

- **When**: Monado keeps `/tmp/quest1-unworn` while the proximity sensor is uncovered (after 1.5 s). The driver already
  reports it to SteamVR as the headset's proximity.
- **What**: every capture source (the monitors left out: `quest1-mic`, `quest1-mic-aec`, `quest1-mic-clean`, and any
  USB or Bluetooth microphone) and every output (`quest1-output`, USB, Bluetooth, the jack), muted with `pactl`.
- **Back as it was**: only what was unmuted is muted, and only that is unmuted when the headset is put back on (if it is
  still there and still muted). A device the user had muted stays muted. Volumes are never touched. The list of what
  was muted is kept in `~/.local/state/q1qam/unworn-muted.json`, so a restart or a reboot in between still restores it:
  WirePlumber keeps a device's mute across reboots.
- **Where**: a thread of q1qamd (src/q1qam), which always runs, reads the settings from `steamvr.vrsettings`. In steady
  state it only checks the flag's existence every 0.5 s. Its own process would have cost ~10 MB more.

Checked on the headset (taken off, flag present). The settings were set with SteamVR stopped (`vrset.py`), then:
- with both on, the four devices were muted within 0.5 s;
- with the flag removed, as Monado does when the headset is put on, all four were unmuted;
- with `quest1-mic-clean` muted by hand first, taken off then put on: the other three came back and it stayed muted;
- with both set back off, nothing was left muted and no list remained.

After a SteamVR restart, the merged schema has the two entries. Not checked worn: the settings page itself, and the
1.5 s delay as it feels.

Each setting alone, the same day (the values written to `steamvr.vrsettings`, which q1qamd reads, while SteamVR held
both off; back to off at the end):
- **Microphone only**: taken off, the three sources were muted and the output was not; put on, the three came back.
  With `quest1-mic-clean` muted by hand first, it stayed muted.
- **Sound only**: taken off, the output was muted and the sources were not; put on, it came back. With the output
  muted by hand first, it stayed muted.
- **Turned off while taken off**: what it had muted came back at once.

## 2026-12-18: boot the ADSP alongside the binder managers (#128)

The ADSP already uses QRTR, pd-mapper and remote file services. Preserve those dependencies
and the pd-mapper registration interval. Move them into android-modem-rpc.service. A missing
process fails that stage after a bounded wait. The separate core holds the subsystem reference
and starts the binder managers. Nothing reloads the modem.

With the split, RPC finished at 7.058 s. Audio began at 7.287 s while core was starting
(7.283–7.615 s). The card registered and audio was ready at 9.021 s. The kernel registered
wlan0, the tracking bridge published valid poses, and no units failed. This measured
329 ms of overlap. Total boot time varied with other services. The audio service marks
/run/quest1-audio-ready after its initial PipeWire restart so the movie can attach safely.

### Startup movie waits for the real output (2026-12-18)

`q1splash-play` previously attached a `pacat` helper to the Pulse socket as soon as the
socket appeared; when PipeWire restarted at startup or the card was not yet the default
sink, the opening sound could start late or land on `auto_null`. The player now polls for
up to 8 s for `/run/quest1-audio-ready`, `/run/user/1000/pulse/native` and a non-`auto_null`
default sink (`pactl get-default-sink`), then prerolls the movie's picture and sound together
through a single GStreamer pipeline (`pulsesink "server=unix:$P" provide-clock=false`).
There is no leaky queue and no `pacat`; if no output appears in 8 s it plays silently and
still shows the picture.

On the 2026-12-18 worn boot the card was ready at 9.378 s, `q1splash-play: audio output
ready` at 9.771 s (during the earlier PipeWire restart, before the movie started), 270
frames with 0 failed commits by 14.827 s, and the last frame held to the Monado handoff at
20.543 s. The default sink was `quest1-output`; 0 units failed.

## 2026-12-22: WirePlumber leaves the SoC's video nodes alone

WirePlumber also watches cameras. At each boot, 10-12 s in, while the tracking's cameras power up, it opened every V4L2
node of the SoC: the four camera sensors, the video decoder and encoder, the JPEG block and the display rotator. Each
camera sensor logged kernel warnings with their stacks (`v4l2-ioctl.c:1039`, 27 a boot), and the JPEG block and the
rotator were offered to apps as two cameras, "Unknown device (V4L2)". `holo-audio.sh` now writes
`/etc/wireplumber/wireplumber.conf.d/50-quest1-video.conf`, which turns off the devices named after the SoC's own blocks
(`platform-...qcom...`). A USB webcam comes through `a800000.ssusb` and does not match.

Checked with one boot each, same boot image: 27 warnings -> 0, no video device left in `wpctl status`, the speakers, the
microphone and its filters as before. Whether it is the camera power-up race of issue #21 is not known: that timeout was in
neither boot. Not checked: a USB webcam plugged in.

## 2026-12-22: a crash of the audio DSP no longer takes the headset down

The headset lay on a table, charging, when the ADSP crashed (`crash_count` 1, the first one seen). What followed, from the logs:

- 16:17:06: the kernel reloads the ADSP. Meta's trackingservice, whose vision code runs on it, stops on the lost connection
  (`boltlib: hexagon HexagonPatchWarpSearch failed 104`, ECONNRESET) and systemd starts it again. With the panels off the
  cameras have no frame sync, so they stay off until the headset is worn (src/ovrstub/ovr_power.h).
- From then on PipeWire's output had a dead PCM: after an ADSP restart the kernel answers every call with ENETRESET until the
  PCM is closed. PipeWire's real-time data thread (FIFO 88) prepared, wrote and started it again without a pause, some 40 000 times a
  second with two lines of log each, for 7 minutes. systemd-journald and the kernel log took the rest.
- 16:23:18: the headset is worn. Tracking is back after 2 s, the picture stutters, SteamVR's locks run out of time at 16:23:30
  (`clearing futex due to timeout of (2000)ms`), Steam's web helper aborts in vrclient at 16:23:36, Steam's interface restarts.
- The sound stayed off after that: the PCM sat in `PREPARED` with its pointers at 0.

`quest1-jack` now also watches the ADSP (class `Adsp`, no new daemon): it sleeps in `poll()` on the subsystem's `state` in sysfs,
which the kernel wakes at each change, and looks every 5 s in case a wake-up was missed. (`/proc/asound/card0/state` is made for
this, but only Qualcomm's own codecs set it: it stays ONLINE with our CM7104.) When the DSP goes away it suspends the PipeWire nodes, which
closes the PCM; when it is back it runs `holo-audio start` and plays 0.1 s of silence, which opens the node again
(`pactl suspend-sink ... 0` does nothing by itself). PipeWire is not restarted: Steam's sound would not come back.
The DSP's own reason for the crash goes to `/var/log/quest1-adsp.log`.

Checked on the headset: the dead PCM of that crash was brought back by closing it (178 ms), without a restart of PipeWire or Steam.
Then twice with a made-up DSP state and the real output: closed after 0.4 s, `RUNNING` again 0.8 s after the DSP's return. Not
checked: a real second crash (nothing on this kernel can provoke one), so neither the kernel's wake-up. Why the ADSP crashed is not
known: its reason had left the kernel log, flushed by the flood.

**The second real crash, the same day at 19:36** (`Watchdog bite received from adsp!`, "SFR Init: wdog or kernel error suspected":
the DSP hung, and says no more), panels on, two CPU benches running. The tracking service stopped and was back 5.5 s after the last
head sample, by itself; SteamVR and Steam went on. PipeWire had its output, but nobody listened to it. What hangs the DSP is still
not known.

## 2026-12-22: headphones plugged in during a sleep

After each sleep `holo-audio` sets the mixer up again, with the sound on the speakers, and `quest1-jack` only switches when
the jack changes: headphones that stayed plugged in were silent, and the speakers played. The start now ends with a restart of
`quest1-jack`, which reads the jack as it starts. At boot it has not run yet and nothing changes. Found by reading; test:
`tests/test_holo_audio.py`. On the headset (2026-12-22): `holo-audio start` run by hand replaces `quest1-jack`, which reads the
jack again, and the sound stays on. Only the wake from a kernel suspend calls it (not the awake standby, a PC on the USB
port). Not checked: such a wake with headphones in.

Also, q1qamd's mute at take-off (above, 2026-12-15): when it was restarted while the headset was off, it forgot the devices it
had muted if PipeWire had not made them yet, and the sound stayed muted. It waits for them, 60 s at most.

2026-12-22 (user, twice): the microphone was silent in every app until its volume was moved in Steam's quick settings, which
showed it at full. The log of the boot: "unmuted sources []", and a second later "taken off: muted sources ['quest1-mic',
'quest1-mic-aec']", without `quest1-mic-clean`, the one apps record. q1qamd had looked before WirePlumber gave that device the mute
it had before the restart, then took it for the user's own, each time the headset was put on. For its first minute it now looks
again, every 2 s, at what it had to bring back, once per device (`tests/test_unworn_mute.py`). On the headset since 2026-12-23:
PipeWire, WirePlumber and q1qamd restarted at once, the three sources are open; the race itself did not come back there.

## 2026-12-23: 5 ms less between a voice and the application, 10 more to try (issue #15)

**Where the microphone's delay is, on the headset**, timed with clicks sent through copies of the filters in a PipeWire client of its
own (`tools/headset-dev/micprobe.c`, `micprobe.sh`: digital all the way, no speaker and no microphone):

| | Before, ms | Now, ms | With the shorter periods |
| --- | ---: | ---: | ---: |
| the card's period: a voice waits for its end | 20 | 20 | 10 |
| the echo canceller (WebRTC's block, 480 samples) | 9.1 | 9.1 | 9.1 |
| the fan's filter (`q1denoise`) | 10.7 | 5.3 | 5.3 |
| in all | 39.8 | 34.4 | 24.4 |

Then Steam Link VR: vrlink sends the samples as they are (no codec), with a parity packet every two, and the PC's driver holds
them in a buffer made for 50 ms (`CAudioJitterBuffer`, read in it; only the PC sets it). Of the 107-167 ms PC -> headset -> PC of
2026-11-30, that is about half.

- **The fan's filter** looks at the same 512-sample frames, but every 128, through a window that falls over the last 128 samples, and
  gives out their last 256 only. Same quality on a synthetic voice over the fan's level of noise (-18, -28 and -34 dBFS): 20 ms
  frames cut by over 6 dB 0, 0 and 0.4 % (the same before), signal to noise 21.4, 16.4 and 12.1 dB (21.5, 16.6, 12.4), the pauses at
  -61.6 dBFS (-61.7). It takes 1.5 times the CPU it did (timed on a PC). `test_denoise.c`.
- **Periods of 480 samples: ready, not in place.** For the card's output and microphone (960 since 2026-11-17), with 480 of headroom on
  the output: as much sound stays ahead of the ADSP as before. On the headset, sinks muted, the microphone read and thrown away: no error in 10 s,
  then none in 9 s with ten busy loops on the eight cores (one in each with 960), one resync at the start, PipeWire's CPU 457 ticks
  against 438. Without the headroom, two more errors: not kept.
- `mic-check.sh` counted PipeWire's status lines (`max_resync`) as resyncs: fixed.

They change the output too, so they wait for the user's ear: does the sound crackle with Steam at work? To try them on the headset,
as root (then restart Steam, its sound does not come back by itself):

```sh
cd /etc/pipewire/pipewire.conf.d && sed -i 's/period-size = 960/period-size = 480/; s/period-num = 4/period-num = 8/; s/^\( *\)api.alsa.disable-mmap = true/&\n\1api.alsa.headroom = 480/' 50-quest1-audio.conf && sed -i 's#node.latency = 960/48000#node.latency = 480/48000#' 51-quest1-mic-aec.conf && runuser -u steamos -- env XDG_RUNTIME_DIR=/run/user/1000 systemctl --user restart pipewire pipewire-pulse wireplumber
```

`holo-audio install` puts the usual ones back.

## 2026-12-25: no sound in the spectator view: the watching Steam mutes a Steam Frame

The user: the spectator view (Remote Play from the headset, docs/desktop.md) has no sound on the PC. Read in the logs of both sides and
in the Windows client's `streaming_client.exe`; no session was run for it and nothing is changed on the headset.

**The headset sends its sound.** In each of the eight sessions in Steam's `streaming_log.txt` (2026-12-23 to 25) Steam records the right
source by name: "PulseAudio: Recording on device quest1-output.monitor", "Connected ... not suspended", 48 kHz stereo. That is the output's
monitor, so every sound of the headset, vrlink's included, and never the microphone. "Signal levels" is the RMS of one read
of the source, once a minute, not of the whole minute (read in the Windows client's SteamUI.dll, same source); "---" is digital silence.
The four lines there are: -50.4 / -46.5 dB on 2026-12-23, then "---" three times. So Steam did capture sound once; the three others only
say that nothing played at those instants.

**The client that watches is muted**, for one of two reasons:

- Steam does it by itself. The headset's Steam says in the session's first message (`CNegotiationInitMsg.gaming_device_type`) that it
  is a Steam Frame (5001, ours since 2026-11-16, docs/frame-mode.md). The client then starts muted, with the toast "Auto-muting audio from
  Steam Frame", unless its viewer has chosen before. The PC still had the stream's sound on 2026-11-09, before we were a Frame.
- The viewer's own choice, kept for all later sessions in `%APPDATA%/Valve Corporation/SteamLink/streamplayer.bin` (`audio_config.mute`).
  On the user's PC it says muted, last written on 2026-11-17: this is what silences it today.

Both end the same way: the sound button ("Unmute volume") of the stream window's own menu, once; the choice is kept. Not
done on the headset: giving another device type for this message alone would mean rewriting Steam's messages, against what Valve chose.

**Open: a stream from the same PC.** The client plays on Windows' default output. During Steam Link VR that is "Steam
Streaming Speakers", which vrlink sends to the headset (it was the default from 13:25:52 to 13:31:01 on 2026-12-25, the spectator ran
at 13:27:16). Unmuted then, the headset's sound should come back to it, be recorded again, and so on: an echo that feeds itself, and nothing
on the PC's own speakers. Deduced, not heard: the mute has hidden it. To be tried with the headset's outputs switched off before anyone unmutes during
such a stream.
