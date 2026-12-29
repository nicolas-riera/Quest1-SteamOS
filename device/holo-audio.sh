#!/bin/sh
# Native audio on the Quest 1 (no Android): speakers, 3.5 mm jacks and microphones through
# ALSA -> PipeWire (pipewire-pulse for SteamVR's vrcompositor and Steam), plus the hardware
# volume buttons. See docs/audio.md.
#
# Hardware path: ALSA PCM -> ADSP (q6 ASM/ADM/AFE over APR) -> primary MI2S -> C-Media CM7104
# DSP codec (cm710x, I2C 8-002c) -> speaker amp / headphone driver; mics come back the same way.
# The sound card (msm8998-cm710x_pvt_revB-snd_card) only registers once the ADSP runs: its
# ION/voice platforms are APR child devices, created ~100 ms after the ADSP is up. Android boots
# the ADSP in late-fs (init.monterey.rc: write /sys/kernel/boot_adsp/boot 1); the codec then
# downloads its own DSP firmware (CM710X.bin) over SPI. Both images come from /run/fw
# (holo-android-blobs).
#
# Usage (on the headset, as root):
#   holo-audio.sh install   packages, ALSA UCM profile, holo-audio.service (NOT enabled),
#                           PipeWire user units, volume-button daemon (enabled)
#   holo-audio start        boot the ADSP once, wait for the card, apply the static mixer setup
#   holo-audio enable       boot the ADSP at every boot (only once `start` was verified by hand)
#   holo-audio status
#   holo-audio ucm          (re)write only the UCM profile
#   holo-audio volkeys      (re)install only the volume-button daemon
#   holo-audio jack         (re)install only the 3.5 mm jack daemon (speaker/headphone switching)
# Never write 0 to /sys/kernel/boot_adsp/boot: that shuts the running ADSP down (subsystem_put).
set -e
L=/run/holo-audio
UCMDIR=/usr/share/alsa/ucm2/Quest1

card_index() { sed -n 's/^ *\([0-9]\+\) \[.*\]: msm8998-cm710x.*/\1/p' /proc/asound/cards | head -1; }

adsp_subsys() {
	for s in /sys/bus/msm_subsys/devices/*; do
		if [ "$(cat "$s/name")" = adsp ]; then echo "$s"; return; fi
	done
}

start() {
	mkdir -p $L
	# the microphones' names in the headset's language (src/q1lang): before PipeWire reads them
	python3 /usr/local/lib/q1lang/q1lang.py audio-names || true
	fresh=
	if [ -z "$(card_index)" ]; then
		fresh=1
		s=$(adsp_subsys)
		[ -n "$s" ] || { echo "holo-audio: no adsp subsystem"; exit 1; }
		for f in adsp.mdt adsp.b00 adsp.b11 CM710X.bin; do
			[ -r /run/fw/$f ] || { echo "holo-audio: /run/fw/$f missing (holo-android-blobs?)"; exit 1; }
		done
		# An ADSP crash must restart only the ADSP (SSR "RELATED"); at "SYSTEM" level any ADSP
		# error fatal panics the kernel and the headset reboots into Android. Never touch the modem.
		echo RELATED > "$s/restart_level"
		[ "$(cat "$s/restart_level")" = RELATED ] || { echo "holo-audio: cannot set adsp restart_level"; exit 1; }
		# once per boot (the loader itself is also a no-op once the ADSP is loaded)
		if [ "$(cat "$s/state")" != ONLINE ] && [ ! -e $L/adsp-booted ]; then
			touch $L/adsp-booted
			echo "holo-audio: booting the ADSP"
			echo 1 > /sys/kernel/boot_adsp/boot
		fi
		# PIL load + "error ready" handshake (the kernel gives up after 10 s), then the card
		i=0
		while [ "$(cat "$s/state")" != ONLINE ] && [ $i -lt 75 ]; do sleep 0.2; i=$((i + 1)); done
		echo "holo-audio: adsp $(cat "$s/state") after $((i / 5)) s"
		i=0
		while [ -z "$(card_index)" ] && [ $i -lt 75 ]; do sleep 0.2; i=$((i + 1)); done
	fi
	c=$(card_index)
	[ -n "$c" ] || { echo "holo-audio: no sound card after ADSP boot (see journalctl -k)"; exit 1; }
	# UCM lookup key = the card's driver field; follow it if it ever differs from the installed one
	d=$(sed -n "s/^ *$c \[.*\]: \([^ ]*\) - .*/\1/p" /proc/asound/cards)
	if [ -n "$d" ] && [ -e $UCMDIR/Quest1.conf ] && [ ! -e "/usr/share/alsa/ucm2/conf.d/$d/$d.conf" ]; then
		mkdir -p "/usr/share/alsa/ucm2/conf.d/$d"
		ln -sfn ../../Quest1/Quest1.conf "/usr/share/alsa/ucm2/conf.d/$d/$d.conf"
	fi
	# static setup = the "initial mixer settings" of Android's mixer_paths_cm710x_pvt_revB.xml:
	# primary MI2S at 48 kHz, 24-bit, stereo; Meta's speaker EQ for the CM7104 DSP.
	# Routing and the speaker/headphone switches are done per device by the UCM profile.
	# One amixer process for the whole setup: 25 separate forks took ~1 s at boot (2026-12-18, card
	# ready 1.18 s after the ADSP was ONLINE); amixer -s reads cset lines from stdin. It exits 0
	# even for a control that does not exist, so this trusts the card's fixed control names.
	{
		echo "cset name='PRIM_MI2S_RX Format' S24_3LE"
		echo "cset name='PRIM_MI2S_TX Format' S24_3LE"
		echo "cset name='PRIM_MI2S_RX Channels' Two"
		echo "cset name='PRIM_MI2S_TX Channels' Two"
		echo "cset name='EQ Pre Gain' 10"
		# The microphone's codec gain at -9 dB (11 of 0..31, -17.25..+6 dB in 0.75 dB steps): the codec's default, 2
		# (-15.75 dB), made the voice far too quiet (user, 2026-11-17). Louder, a voice worn hits a ceiling after this
		# volume, 0.86 of full scale, and the echo canceller's output goes over full scale from there (its filters
		# overshoot the flattened peaks by up to x1.16). Worn in VRChat, 2026-12-14 (docs/audio.md): at 0 dB (23) 243
		# clipped samples a second, the voice -14 dBFS RMS; at -4.5 dB (17) 54; at -9 dB 1.7, the voice -20.5 dBFS.
		echo "cset name='MIC Volume' 11,11"
		b=1
		for g in 25 25 25 24 22 21 18 17 13 14 20 24 24 22 25 26 27 28 28; do
			echo "cset name='EQ Band $b' $g"; b=$((b + 1))
		done
	} | amixer -q -c "$c" -s >/dev/null || echo "holo-audio: cannot set the static mixer"
	# routing: WirePlumber does not drive the card (install_pipewire_nodes), so the UCM verb and
	# devices are applied here; the mixer keeps them after alsaucm exits
	output speaker
	# or the headphones, which quest1-jack only puts back when they are plugged in again: after a sleep the sound went to
	# the speakers. It reads the jack as it starts. (At boot it runs after this: nothing to restart.) Not when it is the
	# one that calls this, to bring the sound back after an ADSP crash: it would end itself half way.
	[ -n "${QUEST1_JACK:-}" ] || systemctl try-restart --no-block quest1-jack.service 2>/dev/null || true
	# The ADSP's messages (q6asm write done -> period elapsed, which PipeWire waits for) arrive in the LPASS glink
	# receive thread, which the kernel makes SCHED_FIFO 1: below Meta's tracking (FIFO 48-49), SteamVR (50) and
	# Monado. Just below PipeWire's data loop (88); it works < 1 ms at a time.
	for p in $(pgrep -x lpass_smem_glin); do chrt -f -p 87 "$p" || true; done
	echo "holo-audio: card $c ready"
	# The user's PipeWire may have started before the card existed: restart it to pick it up. Only when this call made
	# the card: quest1-standby runs `start` again at each wake (the mixer is reset by the suspend), and a PipeWire
	# restart there left Steam silent, as its web helper's audio never reconnects (2026-12-16, the first kernel suspend).
	if [ -n "$fresh" ]; then
		systemctl --user -M steamos@ try-restart pipewire.service pipewire-pulse.service wireplumber.service 2>/dev/null ||
			systemctl --user -M steamos@ start pipewire.socket pipewire-pulse.socket 2>/dev/null || true
	else
		systemctl --user -M steamos@ start pipewire.socket pipewire-pulse.socket 2>/dev/null || true
	fi
}

# output speaker|headphones: route MultiMedia1 to the speakers or the 3.5 mm jack (mic always on)
output() {
	c=$(card_index)
	[ -n "$c" ] || { echo "holo-audio: no sound card"; exit 1; }
	case "$1" in
	speaker) on=Speaker off=Headphones ;;
	headphones) on=Headphones off=Speaker ;;
	*) echo "usage: holo-audio output speaker|headphones"; exit 1 ;;
	esac
	alsaucm -c "hw:$c" set _verb HiFi set _disdev "$off" set _enadev "$on" set _enadev Mic ||
		echo "holo-audio: alsaucm failed"
}

status() {
	cat /proc/asound/cards
	s=$(adsp_subsys)
	[ -z "$s" ] || echo "adsp: $(cat "$s/state"), restart_level $(cat "$s/restart_level"), crashes $(cat "$s/crash_count")"
	c=$(card_index); [ -n "$c" ] || exit 0
	for n in 'PRI_MI2S_RX Audio Mixer MultiMedia1' 'MultiMedia1 Mixer PRI_MI2S_TX' 'Speaker Switch' \
		'Headphone Switch' 'Mic Switch' 'Headphone Volume' 'Speaker Volume' 'MIC Volume' 'Headphone Jack'; do
		printf '%s: ' "$n"; amixer -c "$c" cget "name=$n" 2>/dev/null | sed -n 's/^ *: values=//p'
	done
}

install_ucm() {
	# ALSA UCM2 profile (what PipeWire/WirePlumber use to build the sink/source and its ports).
	# alsa-lib looks it up as conf.d/<card driver>/<card driver>.conf; the driver field is the
	# DT card name truncated to 15 characters.
	mkdir -p $UCMDIR /usr/share/alsa/ucm2/conf.d/msm8998-cm710x_
	cat > $UCMDIR/Quest1.conf <<'EOF'
# Oculus Quest 1 (MSM8998 ADSP + C-Media CM7104 on primary MI2S) - installed by holo-audio.sh
Syntax 4

SectionUseCase."HiFi" {
	File "/Quest1/HiFi.conf"
	Comment "Speakers, 3.5 mm jacks and microphones"
}
EOF
	cat > $UCMDIR/HiFi.conf <<'EOF'
# Routing from Android's mixer_paths_cm710x_pvt_revB.xml:
#   deep-buffer-playback = PCM 0 (MultiMedia1) -> PRI_MI2S_RX, audio-record = PRI_MI2S_TX -> PCM 0
#   "speaker" / "headphones" / "headset-mic" device paths -> CM7104 switches
SectionVerb {
	EnableSequence [
		cset "name='PRIM_MI2S_RX Format' S24_3LE"
		cset "name='PRIM_MI2S_TX Format' S24_3LE"
		cset "name='PRIM_MI2S_RX Channels' Two"
		cset "name='PRIM_MI2S_TX Channels' Two"
		cset "name='PRI_MI2S_RX Audio Mixer MultiMedia1' 1"
		cset "name='MultiMedia1 Mixer PRI_MI2S_TX' 1"
	]
	DisableSequence [
		cset "name='PRI_MI2S_RX Audio Mixer MultiMedia1' 0"
		cset "name='MultiMedia1 Mixer PRI_MI2S_TX' 0"
	]
	Value {
		TQ "HiFi"
	}
}

SectionDevice."Speaker" {
	Comment "Speakers"
	ConflictingDevice [
		"Headphones"
	]
	EnableSequence [
		cset "name='EQ Switch' 1"
		cset "name='Headphone Switch' 0,0"
		cset "name='Headphone Volume' 86,86"
		cset "name='Speaker Switch' 1,1"
	]
	DisableSequence [
		cset "name='Speaker Switch' 0,0"
	]
	Value {
		PlaybackPriority 100
		PlaybackPCM "hw:${CardId},0"
		PlaybackChannels 2
	}
}

SectionDevice."Headphones" {
	Comment "Headphones (3.5 mm)"
	ConflictingDevice [
		"Speaker"
	]
	EnableSequence [
		cset "name='EQ Switch' 0"
		cset "name='Speaker Switch' 0,0"
		cset "name='Headphone Switch' 1,1"
	]
	DisableSequence [
		cset "name='Headphone Switch' 0,0"
	]
	Value {
		PlaybackPriority 200
		PlaybackPCM "hw:${CardId},0"
		PlaybackChannels 2
		JackControl "Headphone Jack"
	}
}

SectionDevice."Mic" {
	Comment "Microphones"
	EnableSequence [
		cset "name='Mic Switch' 1,1"
	]
	DisableSequence [
		cset "name='Mic Switch' 0,0"
	]
	Value {
		CapturePriority 100
		CapturePCM "hw:${CardId},0"
		CaptureChannels 2
	}
}
EOF
	ln -sfn ../../Quest1/Quest1.conf /usr/share/alsa/ucm2/conf.d/msm8998-cm710x_/msm8998-cm710x_.conf
}

install_volkeys() {
	# Volume buttons -> volume of PipeWire's default sink, as steamos (owner of the PipeWire
	# session that Steam and SteamVR use). Reads /dev/input (group input) without grabbing it.
	cat > /usr/local/bin/quest1-volkeys <<'EOF'
#!/usr/bin/python3
# Quest 1 hardware volume buttons -> PipeWire default sink volume (wpctl).
# VOLUMEUP comes from gpio-keys, VOLUMEDOWN from qpnp_pon (which also carries KEY_POWER).
# The devices are only read, never grabbed (no EVIOCGRAB): the power key keeps reaching
# logind and anyone else; this daemon ignores every key but the two volume keys.
# Holding a key repeats the step after REPEAT_DELAY, every REPEAT_RATE.
import os
import select
import struct
import subprocess
import sys
import time

KEY_VOLUMEDOWN, KEY_VOLUMEUP = 114, 115
EV_KEY = 1
EVENT = struct.Struct("llHHi")  # struct input_event on 64-bit: timeval, type, code, value
STEP = os.environ.get("QUEST1_VOLUME_STEP", "5%")
REPEAT_DELAY, REPEAT_RATE = 0.4, 0.12
NAMES = ("gpio-keys", "qpnp_pon")
WAKE = "/run/user/1000/quest1-menus-wake"  # src/memguard/q1_menuhold.h


def find_devices():
    devs = []
    for ev in sorted(os.listdir("/sys/class/input")):
        if not ev.startswith("event"):
            continue
        try:
            with open(f"/sys/class/input/{ev}/device/name") as f:
                name = f.read().strip()
        except OSError:
            continue
        if name in NAMES:
            devs.append(f"/dev/input/{ev}")
    return devs


def step(key):
    try:  # Steam's page draws the bar, and stands still beside a game
        open(WAKE, "a").close()
    except OSError:
        pass
    sign = "+" if key == KEY_VOLUMEUP else "-"
    cmd = ["wpctl", "set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", STEP + sign]
    try:
        if key == KEY_VOLUMEUP:
            subprocess.run(["wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "0"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3)
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3)
    except (OSError, subprocess.SubprocessError) as e:
        print(f"quest1-volkeys: wpctl failed: {e}", file=sys.stderr, flush=True)


def main():
    paths = find_devices()
    if not paths:
        sys.exit("quest1-volkeys: no gpio-keys/qpnp_pon input device")
    fds = [os.open(p, os.O_RDONLY | os.O_NONBLOCK) for p in paths]
    print(f"quest1-volkeys: watching {' '.join(paths)}", flush=True)
    held, next_repeat = None, 0.0
    while True:
        timeout = max(0.0, next_repeat - time.monotonic()) if held else None
        ready, _, _ = select.select(fds, [], [], timeout)
        for fd in ready:
            try:
                data = os.read(fd, EVENT.size * 64)
            except BlockingIOError:
                continue
            for off in range(0, len(data) - EVENT.size + 1, EVENT.size):
                _, _, etype, code, value = EVENT.unpack_from(data, off)
                if etype != EV_KEY or code not in (KEY_VOLUMEUP, KEY_VOLUMEDOWN):
                    continue
                if value == 1:  # press (kernel autorepeat, value 2, is ignored)
                    held, next_repeat = code, time.monotonic() + REPEAT_DELAY
                    step(code)
                elif value == 0 and code == held:
                    held = None
        if held and time.monotonic() >= next_repeat:
            step(held)
            next_repeat = time.monotonic() + REPEAT_RATE


if __name__ == "__main__":
    main()
EOF
	chmod 755 /usr/local/bin/quest1-volkeys
	cat > /etc/systemd/system/quest1-volkeys.service <<'EOF'
[Unit]
Description=Quest 1 volume buttons -> PipeWire volume
Wants=user@1000.service
After=user@1000.service

[Service]
User=steamos
SupplementaryGroups=input
Environment=XDG_RUNTIME_DIR=/run/user/1000
ExecStart=/usr/local/bin/quest1-volkeys
Restart=always
RestartSec=2
Nice=-5

[Install]
WantedBy=multi-user.target
EOF
	systemctl daemon-reload
	systemctl enable --now quest1-volkeys.service
}

install_jack() {
	# The 3.5 mm jacks: since WirePlumber no longer drives the card (2026-11-01, install_pipewire_nodes), nothing
	# switched the output on a plug any more (user, 2026-12-03: "neither jack works, whatever I plug, nothing
	# happens"). The codec driver reports both jacks (left/right detect GPIOs) as SW_HEADPHONE_INSERT on its
	# "... Headphone Jack" input device: this daemon applies `holo-audio output` on each change, and once at start.
	# It also reopens the sound after a crash of the ADSP (class Adsp): one more daemon would cost its memory.
	cat > /usr/local/bin/quest1-jack <<'EOF'
#!/usr/bin/python3
# Quest 1 3.5 mm jacks -> holo-audio output headphones|speaker, and the sound back after an ADSP crash (docs/audio.md).
import fcntl
import glob
import os
import select
import struct
import subprocess
import sys
import time

EV_SW, SW_HEADPHONE_INSERT = 5, 2
EVENT = struct.Struct("llHHi")
EVIOCGSW = 0x8008451B  # _IOR('E', 0x1b, 8 bytes): the device's current switch states


def find_device():
    for ev in sorted(os.listdir("/sys/class/input")):
        try:
            with open(f"/sys/class/input/{ev}/device/name") as f:
                if ev.startswith("event") and f.read().strip().endswith("Headphone Jack"):
                    return f"/dev/input/{ev}"
        except OSError:
            pass
    return None


def apply(plugged, why):
    out = "headphones" if plugged else "speaker"
    r = subprocess.run(["/usr/local/sbin/holo-audio", "output", out], capture_output=True, text=True, timeout=10)
    print(f"quest1-jack: {why}: {out}{' (' + r.stdout.strip() + ')' if r.stdout.strip() else ''}", flush=True)


class Adsp:
    """The audio DSP crashed: close the PCM at once, open it again when the DSP is back.

    The kernel reloads a crashed ADSP by itself, but a PCM opened before gives an error at every call until it is closed.
    PipeWire does not close it: its real-time thread tried again some 40 000 times a second, each try two lines in
    the logs. On 2026-12-22 that lasted 7 minutes: SteamVR's locks ran out of time, Steam's web helper crashed, the picture
    froze. Suspending the node closes the PCM; PipeWire itself stays, as Steam's sound never comes back after its restart.
    """

    NODES = (("sink", "quest1-output"), ("source", "quest1-mic"))
    PCM = "/proc/asound/card0/pcm0p/sub0/status"
    LOG, LOG_MAX = "/var/log/quest1-adsp.log", 65536
    LOG_CONF = "/etc/quest1/log.conf"

    def __init__(self, base):
        self.base = base
        self.fd = os.open(base + "/state", os.O_RDONLY)  # the kernel wakes a poll() on it at each change
        self.crashes, self.closed = self.count(), False

    @staticmethod
    def find():
        for name in glob.glob("/sys/bus/msm_subsys/devices/*/name"):
            with open(name) as f:
                if f.read().strip() == "adsp":
                    return os.path.dirname(name)
        return None

    def count(self):
        with open(self.base + "/crash_count") as f:
            return int(f.read())

    def online(self):
        return os.pread(self.fd, 64, 0).strip() == b"ONLINE"

    @staticmethod
    def user(*cmd, data=None):
        try:
            return subprocess.run(["runuser", "-u", "steamos", "--", "env", "XDG_RUNTIME_DIR=/run/user/1000", *cmd],
                                  input=data, capture_output=True, timeout=10).returncode == 0
        except subprocess.TimeoutExpired:
            return False

    def close(self):
        return all([self.user("pactl", f"suspend-{kind}", node, "1") for kind, node in self.NODES])

    def playing(self):
        try:
            with open(self.PCM) as f:
                return "RUNNING" in f.read()
        except OSError:
            return False

    def logs_on(self):
        """False with `quest1-log off` (device/q1-log.py, which reads the file the same way)."""
        on = True
        try:
            with open(self.LOG_CONF) as f:
                for line in f:
                    key, sep, value = line.strip().partition("=")
                    if sep and key.strip() == "log":
                        on = value.split()[:1] != ["off"]
        except OSError:
            pass
        return on

    def note(self):
        """The DSP's own words, before the kernel log loses them; kept across a reboot."""
        out = subprocess.run(["dmesg"], capture_output=True, text=True, errors="replace").stdout
        why = [line for line in out.splitlines() if "adsp" in line and ("failure reason" in line or "SFR" in line)]
        text = f"{time.strftime('%F %T')} ADSP crash {self.crashes}: {why[-1] if why else 'no reason in the kernel log'}"
        print("quest1-jack: " + text, flush=True)
        if not self.logs_on():
            return
        try:
            if os.path.exists(self.LOG) and os.path.getsize(self.LOG) > self.LOG_MAX:
                os.replace(self.LOG, self.LOG + ".1")
            with open(self.LOG, "a") as f:
                f.write(text + "\n")
        except OSError:
            pass

    def step(self):
        """One look at the DSP; True when the sound was reopened (the output's route has to be set again)."""
        online, crashes = self.online(), self.count()
        if crashes != self.crashes or not online:
            if not self.closed:
                self.closed = self.close()
            if crashes != self.crashes:
                self.crashes = crashes
                self.closed = True  # even when pactl failed: the reopening below closes again
                self.note()
        if not self.closed or not online:
            return False
        subprocess.run(["/usr/local/sbin/holo-audio", "start"], capture_output=True, timeout=30,
                       env={**os.environ, "QUEST1_JACK": "1"})  # it restarts this daemon otherwise
        for _ in range(5):
            self.close()
            # a node opens again when something plays, `suspend-sink 0` does nothing by itself: 0.1 s of silence
            self.user("pacat", "--raw", "--device=quest1-output", data=bytes(19200))
            if self.playing():
                break
            time.sleep(1)
        print("quest1-jack: the sound is " + ("back" if self.playing() else "still off") + " after the ADSP's restart", flush=True)
        self.closed = False
        return True


def main():
    path = find_device()
    while not path:  # the card registers once the ADSP runs (holo-audio start)
        time.sleep(5)
        path = find_device()
    fd = os.open(path, os.O_RDONLY)
    sw = bytearray(8)
    fcntl.ioctl(fd, EVIOCGSW, sw)
    plugged = bool(sw[0] & (1 << SW_HEADPHONE_INSERT))
    apply(plugged, f"{path} at start")
    base = Adsp.find()
    adsp = Adsp(base) if base else None
    p = select.poll()
    p.register(fd, select.POLLIN)
    if adsp:
        p.register(adsp.fd, select.POLLPRI | select.POLLERR)
    while True:
        # the 5 s: in case a change came without its wake-up
        ready = dict(p.poll(5000 if adsp else None))
        if adsp and adsp.step():
            apply(plugged, "after the ADSP's restart")
        if fd not in ready:
            continue
        data = os.read(fd, EVENT.size * 64)
        for off in range(0, len(data) - EVENT.size + 1, EVENT.size):
            _, _, etype, code, value = EVENT.unpack_from(data, off)
            if etype == EV_SW and code == SW_HEADPHONE_INSERT and bool(value) != plugged:
                plugged = bool(value)
                apply(plugged, "plugged" if plugged else "unplugged")


if __name__ == "__main__":
    sys.exit(main())
EOF
	chmod 755 /usr/local/bin/quest1-jack
	cat > /etc/systemd/system/quest1-jack.service <<'EOF'
[Unit]
Description=Quest 1 3.5 mm jacks -> speaker/headphone output (quest1-jack)
After=holo-audio.service

[Service]
ExecStart=/usr/local/bin/quest1-jack
Restart=always
RestartSec=5

[Install]
WantedBy=multi-user.target
EOF
	systemctl daemon-reload
	systemctl enable quest1-jack.service
	systemctl restart quest1-jack.service
}

# WirePlumber's ALSA monitor (ACP) builds a "Pro Audio" profile for every card by opening each of
# its PCMs: on this card VoIP, SLIMBUS hostless, AFE proxy and other DSP front ends, which the ADSP
# refuses; the first boot ended in an oops in msm_afe_hw_params. PipeWire 1.4 has no switch to skip
# that probe, so WirePlumber ignores the card and PipeWire gets fixed nodes on the only PCM the
# hardware path uses (MultiMedia1, hw:0,0, routed by the UCM HiFi verb that `start` applies).
# No automatic speaker/headphone switching this way (`holo-audio output speaker|headphones`).
install_pipewire_nodes() {
	mkdir -p /etc/wireplumber/wireplumber.conf.d /etc/pipewire/pipewire.conf.d
	cat > /etc/wireplumber/wireplumber.conf.d/50-quest1-audio.conf <<'EOF'
# Quest 1 (holo-audio.sh): the msm8998 card is not probed (see /etc/pipewire/pipewire.conf.d/
# 50-quest1-audio.conf for its nodes)
monitor.alsa.rules = [
  {
    matches = [ { device.name = "~alsa_card.*" } ]
    actions = { update-props = { device.disabled = true } }
  }
  # ... but a USB headset or sound card is wanted (2026-12-23), and becomes the output when it is plugged in, as on SteamOS: above
  # quest1-output's 2000. By its name, so that the headset's own card can never be probed by mistake.
  {
    matches = [ { device.name = "~alsa_card.usb-.*" } ]
    actions = { update-props = { device.disabled = false } }
  }
  {
    matches = [ { node.name = "~alsa_output.usb-.*" } ]
    actions = { update-props = { priority.session = 2500 } }
  }
]
EOF
	# WirePlumber's camera monitor opened every V4L2 node of the SoC while the cameras of the tracking power up: the four
	# camera sensors, the video decoder and encoder, the JPEG block and the display rotator (27 kernel warnings with
	# their stacks at each boot, 10-12 s), then offered the last two to apps as cameras (2026-12-22). None is one. A USB
	# webcam (platform-a800000.ssusb-usb-...) does not match and still works.
	cat > /etc/wireplumber/wireplumber.conf.d/50-quest1-video.conf <<'EOF'
# Quest 1 (holo-audio.sh): the SoC's own V4L2 nodes are not cameras for apps
monitor.v4l2.rules = [
  {
    matches = [ { device.name = "~v4l2_device.platform-.*qcom.*" } ]
    actions = { update-props = { device.disabled = true } }
  }
]
EOF
	cat > /etc/wireplumber/wireplumber.conf.d/50-quest1-bluetooth.conf <<'EOF'
# Quest 1 (holo-audio.sh): WirePlumber gives Bluetooth audio to the user of the active seat only, and nobody has one here: Steam is
# a system service. A headphone or a speaker paired, then nothing played on it (2026-12-23).
wireplumber.profiles = {
  main = {
    monitor.bluez.seat-monitoring = disabled
  }
}
# What someone connects becomes the output by itself, as on SteamOS: above quest1-output's 2000 (WirePlumber gives them ~1000). The
# microphone stays the headset's: a Bluetooth one would bring the sound down to telephone quality.
monitor.bluez.rules = [
  {
    matches = [ { node.name = "~bluez_output.*" } ]
    actions = { update-props = { priority.session = 2600 } }
  }
]
EOF
	cat > /etc/pipewire/pipewire.conf.d/50-quest1-audio.conf <<'EOF'
# Quest 1 (holo-audio.sh): speaker/headphone output and microphone on MultiMedia1 (hw:0,0)
context.objects = [
  { factory = adapter
    flags = [ nofail ]
    args = {
      factory.name = api.alsa.pcm.sink
      node.name = "quest1-output"
      node.description = "Quest 1"
      media.class = "Audio/Sink"
      api.alsa.path = "hw:0,0"
      # the msm PCM only moves its pointer at period boundaries: PipeWire's timer-based
      # scheduling then underruns all the time (audible stutter), so use period interrupts
      api.alsa.disable-tsched = true
      # 960 (20 ms), not 1024: the period is the graph's quantum, and the microphone's echo canceller works in
      # blocks of 480; with 1024 it dropped 64 samples of the voice every cycle (crackle, 2026-11-17)
      # (480 with 480 of api.alsa.headroom takes 10 ms off the microphone, no error under load: waits for an ear,
      # docs/audio.md 2026-12-23)
      api.alsa.period-size = 960
      api.alsa.period-num = 4
      # the output and the microphone run on the same codec clock: one clock name, so that PipeWire does not
      # rate-match the microphone to the output (with two names it resynced the capture at every cycle)
      clock.name = "api.alsa.0"
      # read/write instead of mmap: with mmap the msm PCM hands the ADSP one period at a time, the next one
      # only when the ADSP's "write done" for the last has come back through glink, so any delay on that round
      # trip starved the ADSP (crackle on sounds, never heard on silence); with writes each period PipeWire
      # writes goes to the ADSP at once, so it holds what is buffered (2026-11-09)
      api.alsa.disable-mmap = true
      audio.format = "S16LE"
      audio.rate = 48000
      audio.channels = 2
      audio.position = [ FL FR ]
      priority.session = 2000
      priority.driver = 2000
      # always running (silence when nothing plays): closing the PCM when idle ends the ADSP session, and
      # each sound after a silence (Steam's UI clicks) then reopened the whole ASM/ADM/AFE/MI2S/codec chain:
      # a click at each start, and the crackle came and went with how often sounds played (2026-11-08)
      session.suspend-timeout-seconds = 0
      node.pause-on-idle = false
      node.always-process = true
    }
  }
  { factory = adapter
    flags = [ nofail ]
    args = {
      factory.name = api.alsa.pcm.source
      node.name = "quest1-mic"
      node.description = "Quest 1 microphone"
      media.class = "Audio/Source"
      api.alsa.path = "hw:0,0"
      api.alsa.disable-tsched = true
      api.alsa.period-size = 960
      api.alsa.period-num = 4
      clock.name = "api.alsa.0"
      audio.format = "S16LE"
      audio.rate = 48000
      audio.channels = 1
      audio.position = [ MONO ]
      # above the output's monitor (2000), else WirePlumber makes that the default source and
      # Steam finds no microphone
      priority.session = 2100
    }
  }
]
EOF
	# Echo cancellation + noise suppression for the microphone (2026-11-16): the mic picked up the speakers
	# and the fan. PipeWire's echo-cancel module (WebRTC) taps quest1-output's monitor as the echo reference
	# (monitor.mode: no echo-cancel sink, so game audio goes straight to quest1-output, no added latency) and
	# offers quest1-mic-aec, which WirePlumber prefers as default source (priority above quest1-mic's 2100)
	# so Steam voice, SteamVR and apps use it. It only processes while something records from it
	# (node.passive). AGC (gain_control) is off: it pumps the fan's noise up between words (the codec's gain is
	# raised instead, holo-audio start). Noise and transient suppression are off (2026-12-08, worn recording, the
	# user talking over a voice played at full volume: the echo reached the mic ~30 dB under the voice, near the
	# fan's noise; WebRTC's noise suppression cut 21 % of the voice's 20 ms frames by over 6 dB while the speakers
	# played, the transient suppressor 20 % even with nothing playing; with the canceller alone, 8 % and 0.3 %;
	# docs/audio.md). The user wants the voice clear first, a faint echo or fan left in the pauses is acceptable.
	cat > /etc/pipewire/pipewire.conf.d/51-quest1-mic-aec.conf <<'EOF'
# Quest 1 (holo-audio.sh): echo cancellation for quest1-mic
context.modules = [
  { name = libpipewire-module-echo-cancel
    flags = [ nofail ]
    args = {
      library.name = aec/libspa-aec-webrtc
      monitor.mode = true
      # the graph's quantum (the output's period): WebRTC works in 480-sample blocks, the module turns
      # 960 of them per cycle into its output
      node.latency = 960/48000
      capture.props = {
        node.name = "quest1-mic-aec-capture"
        target.object = "quest1-mic"
        node.passive = true
        # the microphone is mono: without these the module ran WebRTC on two copies of it (stereo, the
        # module's default), ~10 % of a core more while recording (2026-11-30); the echo reference stays stereo
        audio.channels = 1
        audio.position = [ MONO ]
      }
      source.props = {
        node.name = "quest1-mic-aec"
        node.description = "Microphone (echo cancelled)"
        media.class = Audio/Source
        priority.session = 2200
        audio.channels = 1
        audio.position = [ MONO ]
      }
      aec.args = {
        webrtc.gain_control = false
        webrtc.noise_suppression = false
        webrtc.transient_suppression = false
      }
    }
  }
]
EOF
	# WirePlumber remembers the default source it was last given (default-nodes) and prefers it to
	# the priorities: point a remembered quest1-mic at the processed source (only effective while
	# WirePlumber is stopped, e.g. when the image is built; a running one rewrites the file)
	f=/home/steamos/.local/state/wireplumber/default-nodes
	if [ -f "$f" ]; then
		sed -i 's/^default.configured.audio.source=quest1-mic$/default.configured.audio.source=quest1-mic-aec/' "$f"
	fi
	install_denoise
	# no rtkit on Holo: let the user's PipeWire raise its own data threads to real time
	# (module-rt), or vrcompositor's CPU load makes it underrun. Applies from the next login.
	mkdir -p /etc/systemd/system/user@.service.d
	cat > /etc/systemd/system/user@.service.d/50-quest1-rt.conf <<'EOF'
[Service]
LimitRTPRIO=95
LimitNICE=-11
EOF
	systemctl daemon-reload
}

# The fan's noise out of the microphone (2026-12-12, docs/audio.md): the fan reaches the microphone at ~-45 dBFS,
# and games and voice chats that open the microphone on sound kept it open. quest1_denoise (src/q1denoise, a LADSPA
# plugin built by tools/build-native.sh; DNSRC=<a copy of src/q1denoise> builds it here) runs in a filter-chain after
# the echo canceller; its output, quest1-mic-clean, is the default microphone (priority above quest1-mic-aec's 2200).
# Its capture is passive: nothing runs while nothing records it (quest1-aecgate counts its consumers as
# quest1-mic-aec's).
install_denoise() {
	DN=/usr/local/lib/ladspa/quest1_denoise.so
	if [ -n "$DNSRC" ]; then
		mkdir -p /usr/local/lib/ladspa
		gcc -std=gnu11 -O2 -fPIC -shared -fvisibility=hidden -Wall -Wextra -o $DN.new "$DNSRC/quest1_denoise.c" -lm &&
			mv $DN.new $DN
	fi
	if [ ! -f $DN ]; then
		echo "holo-audio: $DN missing (tools/build-native.sh, or DNSRC=): no noise reduction" >&2
		rm -f /etc/pipewire/pipewire.conf.d/52-quest1-mic-denoise.conf
		return 0
	fi
	cat > /etc/pipewire/pipewire.conf.d/52-quest1-mic-denoise.conf <<'EOF'
# Quest 1 (holo-audio.sh): the fan's noise out of the echo-cancelled microphone (src/q1denoise)
context.modules = [
  { name = libpipewire-module-filter-chain
    flags = [ nofail ]
    args = {
      node.description = "Microphone"
      media.name = "Microphone"
      filter.graph = {
        nodes = [
          { type = ladspa name = denoise plugin = /usr/local/lib/ladspa/quest1_denoise.so label = quest1_denoise
            control = { "reduction" = 18 } }
        ]
      }
      audio.rate = 48000
      audio.channels = 1
      audio.position = [ MONO ]
      capture.props = {
        node.name = "quest1-mic-dn-capture"
        target.object = "quest1-mic-aec"
        node.passive = true
      }
      playback.props = {
        node.name = "quest1-mic-clean"
        node.description = "Microphone"
        media.class = Audio/Source
        priority.session = 2300
      }
    }
  }
]
EOF
	# an if, not `[ -f ] && sed`: as a function's last command, a false test returned 1 and `set -e` ended
	# install-image.sh without a word on a fresh image, which has no such file (full-image CI, 2026-12-18)
	f=/home/steamos/.local/state/wireplumber/default-nodes
	if [ -f "$f" ]; then
		sed -i 's/^default.configured.audio.source=quest1-mic\(-aec\)\?$/default.configured.audio.source=quest1-mic-clean/' "$f"
	fi
}

# Only PipeWire's PCM (hw:0,0, MultiMedia1) stays open to users. The card has ~40 other PCMs (MultiMedia2..25,
# hostless and proxy ports, Listen, compress offload) that nothing here uses, and opening them breaks the ADSP: an
# application listing the devices (Audacity's PortAudio opens each, 2026-11-16 19:21) got ADSP_EFAILED, AFE memory
# unmap and ADSP_ENEEDMORE errors on them, after which the microphone's AFE port (0x1001) no longer started
# ("AFE enable for port 0x1001 failed") and every capture was silent until a reboot. Applications reach the card
# through PipeWire (ALSA's default, PulseAudio).
install_pcm_access() {
	cat > /etc/udev/rules.d/72-quest1-sound.rules <<'EOF'
# Quest 1 (holo-audio.sh): the card's PCMs other than hw:0,0 (PipeWire's) are root's only: opening them breaks the ADSP
SUBSYSTEM=="sound", KERNEL=="pcmC0D[1-9]*|comprC0D*", OWNER="root", GROUP="root", MODE="0600", TAG-="uaccess"
EOF
	if [ -d /run/udev ]; then
		udevadm control --reload
		udevadm trigger --subsystem-match=sound
	fi
}

install_aecgate() {
	# The echo canceller only while something records (2026-12-05, docs/audio.md): in monitor mode PipeWire's
	# echo-cancel module runs WebRTC whenever its capture (the microphone) and its reference (quest1-output's monitor)
	# both bring data, and their passive links still run whenever the output plays for someone else: every Steam click
	# sound, a game's sound during a stream. PipeWire's data thread then spent 0.5-0.8 s of a big core per click, 68-70 %
	# of it in WebRTC, with nothing recording. Unlinked reference: 0.12 s. This daemon links the reference only while
	# quest1-mic-aec has a consumer, and links it back when it stops (a dead gate must not leave the microphone mute:
	# without the reference the module outputs nothing). WirePlumber links the reference once, when the module starts,
	# and does not relink it after.
	cat > /usr/local/bin/quest1-aecgate <<'EOF'
#!/usr/bin/python3
# Quest 1: link the echo canceller's reference only while something records quest1-mic-aec (docs/audio.md).
import os
import select
import signal
import subprocess
import sys
import time

SOURCE = "quest1-mic-aec:"  # the processed microphone's output ports
CLEAN = "quest1-mic-clean:"  # the noise filter's output ports (its own capture of SOURCE does not count)
CLEAN_IN = "quest1-mic-dn-capture:"
SINK = "echo-cancel-sink:"  # the module's reference input ports
REF = [("quest1-output:monitor_FL", "echo-cancel-sink:input_FL"), ("quest1-output:monitor_FR", "echo-cancel-sink:input_FR")]


def links():
    out = subprocess.run(["pw-link", "-l"], capture_output=True, text=True, timeout=10).stdout
    res, port = [], None
    for line in out.splitlines():
        if not line.startswith(" "):
            port = line.strip()
        elif "|->" in line and port:
            res.append((port, line.split("|->", 1)[1].strip()))
    return res


def apply(log=True):
    ls = links()
    want = any(o.startswith(CLEAN) or (o.startswith(SOURCE) and not i.startswith(CLEAN_IN)) for o, i in ls)
    have = [(o, i) for o, i in ls if i.startswith(SINK)]
    if want and not have:
        for o, i in REF:
            subprocess.run(["pw-link", o, i], capture_output=True, timeout=10)
        log and print("quest1-aecgate: recording: reference linked", flush=True)
    elif not want and have:
        for o, i in have:
            subprocess.run(["pw-link", "-d", o, i], capture_output=True, timeout=10)
        log and print("quest1-aecgate: nothing records: reference unlinked", flush=True)


def relink(*_):
    try:
        if not any(i.startswith(SINK) for _, i in links()):
            for o, i in REF:
                subprocess.run(["pw-link", o, i], capture_output=True, timeout=10)
    finally:
        sys.exit(0)


def main():
    signal.signal(signal.SIGTERM, relink)
    while True:
        try:
            # one line per link or port change: the state is read again whole at each (they are rare)
            mon = subprocess.Popen(["pw-link", "-l", "-m"], stdout=subprocess.PIPE)
            fd = mon.stdout.fileno()
            while True:
                if not os.read(fd, 65536):
                    break  # PipeWire went away
                while select.select([fd], [], [], 0.05)[0]:  # a burst (its first listing, a stream's ports) at once
                    if not os.read(fd, 65536):
                        break
                apply()
            mon.wait()
        except (OSError, subprocess.SubprocessError) as e:
            print(f"quest1-aecgate: {e}", flush=True)
        time.sleep(2)  # PipeWire restarted, or not up yet


if __name__ == "__main__":
    main()
EOF
	chmod 755 /usr/local/bin/quest1-aecgate
	cat > /etc/systemd/system/quest1-aecgate.service <<'EOF'
[Unit]
Description=Quest 1 echo canceller only while the microphone is recorded (quest1-aecgate)
Wants=user@1000.service
After=user@1000.service

[Service]
User=steamos
Environment=XDG_RUNTIME_DIR=/run/user/1000
ExecStart=/usr/local/bin/quest1-aecgate
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF
	systemctl daemon-reload
	systemctl enable quest1-aecgate.service
	systemctl restart quest1-aecgate.service
}

enable_boot() {
	systemctl enable holo-audio.service
	echo "holo-audio: the ADSP now boots at every boot (holo-audio.service)"
}

do_install() {
	P="pipewire pipewire-pulse pipewire-alsa wireplumber alsa-utils"
	pacman -Q $P >/dev/null 2>&1 || pacman -S --needed --noconfirm $P
	cp -f "$0" /usr/local/sbin/holo-audio
	chmod 755 /usr/local/sbin/holo-audio
	install_ucm
	install_pipewire_nodes
	install_pcm_access
	# Not enabled here: booting the ADSP is enabled with `holo-audio enable` once a manual
	# `holo-audio start` worked. WirePlumber picks the card up whenever it appears (udev).
	cat > /etc/systemd/system/holo-audio.service <<'EOF'
[Unit]
Description=Quest 1 audio: boot the ADSP, sound card setup (CM7104 codec)
Requires=holo-android-blobs.service
# ADSP needs QRTR, pd-mapper and remote files, not the binder managers.
Requires=android-modem-rpc.service
After=holo-android-blobs.service android-modem-rpc.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/holo-audio start
# The Pulse socket alone may predate a required PipeWire restart.
ExecStartPost=/usr/bin/touch /run/quest1-audio-ready
ExecStopPost=/usr/bin/rm -f /run/quest1-audio-ready

[Install]
WantedBy=multi-user.target
EOF
	# PipeWire for every user session (pipewire-pulse serves SteamVR's and Steam's PulseAudio clients)
	systemctl --global enable pipewire.socket pipewire-pulse.socket wireplumber.service
	usermod -aG audio,input steamos 2>/dev/null || true
	install_volkeys
	install_jack
	install_aecgate
	echo "holo-audio: installed; next: holo-audio start (boots the ADSP), then holo-audio enable"
}

case "$1" in
start | status) "$1" ;;
enable) enable_boot ;;
output) output "$2" ;;
install) do_install ;;
ucm) install_ucm; install_pipewire_nodes; install_pcm_access ;;
volkeys) install_volkeys ;;
jack) install_jack ;;
aecgate) install_aecgate ;;
denoise) install_denoise ;;
*) echo "usage: $0 install | start | enable | status | output speaker|headphones | ucm | volkeys | jack | aecgate | denoise"; exit 1 ;;
esac
