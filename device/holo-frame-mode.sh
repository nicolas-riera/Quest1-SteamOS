#!/bin/sh
# "Frame mode" on the native Quest 1: boot straight into Steam's VR shell like the Steam Frame, with
# the Frame's dashboard settings and system power actions. See docs/frame-mode.md.
#   quest1-steamvr.service     SteamVR (vrserver + compositor) as steamos once Monado runs; before
#                              starting it applies the Frame dashboard settings (quest1-frame-settings)
#   quest1-vrsession.service   keep-alive OpenVR client (vrcmd --waitforquit), as vrstart.sh does
#   quest1-frame-dashboard.service  vrdashboard (SteamVR's dashboard process: power menu, systemui),
#                              then opens the dashboard (Steam's VR UI is the main panel)
#   power: logind lets steamos power off / reboot / "suspend" (polkit); suspend is replaced by
#   quest1-standby (no kernel suspend: SteamVR gets PrepareForSleep, /run/quest1-standby is set,
#   a power button press wakes); quest1-powerbutton.service hands the power button to Steam like
#   SteamOS does (short press = Sleep, 1 s press = Steam's power menu); logind ignores it.
# Steam itself (steam.service, steam-q1 -gamepadui) already serves its VR UI as SteamVR overlays
# (valve.steam.gamepadui.main/.bar/.frame.menu), the same non-gamescope path as the Frame's
# BServeVRGamepadUIOverlay; nothing to change there.
# Usage (on the headset, as root): holo-frame-mode.sh install|enable|disable|uninstall
#   install   writes everything, enables the boot units (takes effect at the next boot or with
#             quest1-frame restart); disable/enable only toggle the boot units; uninstall removes
#             all of it (steamvr.vrsettings keeps the dashboard keys, its pre-frame backup is in
#             ~steamos/.local/share/Steam/config/steamvr.vrsettings.pre-frame)
set -e
UNITS="quest1-steamvr.service quest1-vrsession.service quest1-frame-dashboard.service quest1-powerbutton.service"
# The pre-Frame way of showing Steam (device/holo-steam-session.sh): xscreen's flat quad on Monado and its virtual
# Xbox 360 pad from the Touch controllers. In Frame mode Steam's UI is SteamVR overlays and the controllers are
# SteamVR's, so it only left a ghost "controller" in Steam's settings (user, 2026-11-10): off while Frame mode is on.
OLD=steam-screen.service

case "${1:-install}" in
enable)  systemctl enable $UNITS; systemctl disable $OLD 2>/dev/null || true; exit 0 ;;
disable) systemctl disable $UNITS; systemctl enable $OLD 2>/dev/null || true; exit 0 ;;
uninstall)
	systemctl disable --now $UNITS 2>/dev/null || true
	systemctl enable $OLD 2>/dev/null || true
	rm -f /etc/systemd/system/quest1-steamvr.service /etc/systemd/system/quest1-vrsession.service \
		/etc/systemd/system/quest1-frame-dashboard.service /etc/systemd/system/quest1-powerbutton.service \
		/etc/systemd/system/systemd-suspend.service.d/quest1-standby.conf \
		/etc/systemd/system/reboot.target.d/quest1-timeout.conf \
		/etc/systemd/system/poweroff.target.d/quest1-timeout.conf \
		/etc/systemd/logind.conf.d/quest1-power.conf /etc/polkit-1/rules.d/50-quest1-power.rules \
		/usr/local/sbin/quest1-frame-settings /usr/local/sbin/quest1-standby /usr/local/sbin/quest1-frame \
		/etc/quest1/qgl_config-steamvr.txt \
		/usr/local/sbin/quest1-powerbutton
	systemctl daemon-reload
	echo "logind keeps its power key settings until restarted: systemctl restart systemd-logind"
	exit 0 ;;
install) ;;
*) echo "usage: $0 install|enable|disable|uninstall" >&2; exit 1 ;;
esac

# --- Frame dashboard settings ---------------------------------------------------------------------
cat > /usr/local/sbin/quest1-frame-settings <<'EOF'
#!/usr/bin/python3
# Applies the Steam Frame's dashboard settings (frame_hmd_additional.vrsettings of the Frame image)
# to steamvr.vrsettings. Run only while SteamVR is stopped (vrserver rewrites the file). Also clears
# SteamVR's safe mode after a crash, which would otherwise block driver_quest1 at the next start.
import glob, json, os, shutil, sys

P = "/home/steamos/.local/share/Steam/config/steamvr.vrsettings"
FRAME = {
    "dashboard": {
        # power menu (Steam's VR UI shows Sleep / Restart / Shut down; SteamVR calls logind)
        "allowSystemSleep": True,
        "allowSystemRestart": True,
        "allowSystemShutdown": True,
        "allowExitVR": True,
        "expectSteam": True,          # the dashboard waits for Steam instead of showing SteamVR's
        "preferGamepadMode": True,    # Steam's UI driven by the controllers' gamepad inputs
        "allowFreeTransform": True,
        "allowIncognitoMode": True,
        "allowQuickLaunchInVRGamepadUI": True,
        "showOnAppExit": True,
        "maxInlineTabs": 3,
        "scaleSliderMin": 0.5,
        "scaleSliderMax": 2.5,
        "laserRayWidthScale": 0.8,
        "allowPassthroughPortalManager": False,
        # the Frame does not render Steam's VR UI at the headset's refresh rate (CPU)
        "steamMatchesHMDFramerate": False,
    },
    "steamvr": {
        # no desktop-window webhelpers (SteamVR settings/bindings windows nobody sees here)
        "omitDesktopWebhelpers": True,
        "showDashboardSettings": True,
        "laserMouseAutoHideTimeout": 7.0,
        # vrcompositor otherwise ignores the driver's per-channel distortion: no chromatic
        # aberration correction at all (red/cyan fringes towards the edges; 2026-11-03)
        "enableAchromaticDistortion": False,
        # The render resolution is the panels' own (the driver's recommended size, 100 %), and cannot be changed:
        # the Adreno 540 has no headroom for more, and less blurs everything (user, 2026-12-02: no custom
        # resolution by default, not changeable). SteamVR's "Auto" would take 150 % here (its GPU benchmark,
        # GpuSpeed/gpuSpeedRenderTargetScale = 1.5), so the range of every resolution control (SteamVR's video
        # settings, the Performance tab of Steam's quick menu) is 1.0 to 1.0. The Frame's settings: 0.45 to 2.5.
        "supersampleManualOverride": False,
        "supersampleScale": 1.0,
        "recommendedResolutionMultiplierMin": 1.0,
        "recommendedResolutionMultiplierMax": 1.0,
        "showRecommendedResolutionPercentage": False,
    },
}
# The port's own choices (driver selection, Adreno 540 performance), set only where the key is absent:
# a value the user changes in SteamVR's settings stays. Looks (colors, background, tint) are left to the user.
PORT = {
    "steamvr": {
        "forcedDriver": "quest1",
        "requireHmd": True,
        "activateMultipleDrivers": False,
        "enableLinuxVulkanAsync": True,     # high-priority queue for vrcompositor
        "motionSmoothing": False,
        "allowSupersampleFiltering": False,
        "sharpening": False,
        "overlayMips": 1,
        "overlayRenderQuality_2": 1,
        "renderSystemLayerInDistortPass": False,  # True (the Steam Frame's): vrcompositor crashes at its first frame (2026-11-08, again on 2.19.3 2026-12-03)
        "useFacetRenderer": False,
        "depthReprojectionMesh": False,
        "showMirrorView": False,
        "enableHomeApp": False,
    },
    "power": {"pauseCompositorOnStandby": False},
    "audio": {"enableSpatializeGlobal": False, "enableSpatializeSurround": False},
    "camera": {"enableCamera": True},       # passthrough (q1-ptprovider)
    "driver_quest1": {"enable": True},
    # the Frame's own drivers and the PC headsets' ones, shipped in /opt/steamvr, must not claim the HMD
    **{"driver_" + n: {"enable": False} for n in
       ("frame_hmd", "frame_controller", "deckard", "oculus", "lighthouse", "htc", "indexcontroller")},
}

def main():
    if os.path.exists(P) and not os.path.exists(P + ".pre-frame"):
        shutil.copy2(P, P + ".pre-frame")
    d = json.load(open(P)) if os.path.exists(P) else {}
    for sec, kv in PORT.items():
        for k, v in kv.items():
            d.setdefault(sec, {}).setdefault(k, v)
    for sec, kv in FRAME.items():
        d.setdefault(sec, {}).update(kv)
    # with Monado's warp doing the lens distortion and its chromatic aberration (/etc/quest1-warp-lens),
    # vrcompositor's distortion pass is a copy: one sample per pixel instead of three
    try:
        with open("/etc/quest1-warp-lens") as f:
            monado_lens = f.read(1) in ("1", "2")
    except OSError:
        monado_lens = False
    d["steamvr"]["enableAchromaticDistortion"] = monado_lens
    # Not its simplified shaders (the achromatic ones): 0.8 ms of GPU a frame less with a stream (11.8 -> 11.0), but
    # with no overlay in the pass (the chaperone hidden) vrcompositor draws the stream with its plain achromatic
    # shader, which the layer does not replace, and the whole stream turned green (user, 2026-11-17). The layer's sRGB
    # output for them (quest1_modifier.c, qcp_srgb_out) stays, unused while this is off (docs/streaming.md).
    d["steamvr"]["enableSimplifiedShaders"] = False
    # safe mode after a crash (same as /root/vrunsafe.py)
    s = d.setdefault("steamvr", {})
    s["enableSafeMode"] = False
    for k in [k for k in s if "crash" in k.lower() or ("safemode" in k.lower() and k != "enableSafeMode")]:
        del s[k]
    d.setdefault("driver_quest1", {})["blocked_by_safe_mode"] = False
    for f in glob.glob("/home/steamos/.local/share/Steam/logs/vrhw_*.vdf"):
        os.remove(f)
    tmp = P + ".tmp"
    with open(tmp, "w", newline="\n") as f:
        json.dump(d, f, indent=3)
    st = os.stat(os.path.dirname(P))
    os.chown(tmp, st.st_uid, st.st_gid)
    os.replace(tmp, P)

if __name__ == "__main__":
    sys.exit(main())
EOF
chmod 755 /usr/local/sbin/quest1-frame-settings

# --- SteamVR at boot ------------------------------------------------------------------------------
# The Adreno blob renders vrcompositor's passes straight to memory (RenderMode=Direct, its "sysmem"; the Frame sets
# TU_DEBUG=sysmem for vrcompositor the same way): with ~40 small render passes a frame, the tiled path's per-pass
# loads and stores cost a third of its GPU time (docs/direct-scanout.md). SteamVR alone sees this qgl_config.txt
# (bound over the system's in its unit): the system's, plus that key (hashed name, docs/adreno-vk-extensions.md).
# Written here, not when the unit starts: there the bind would make the command read the very file it writes.
# Not for Steam's CEF: tried on steam.service (2026-11-08), a GPU page fault in steamwebhelper, then the headset froze.
mkdir -p /etc/quest1
{ grep -v "RenderMode" /data/vendor/gpu/qgl_config.txt 2>/dev/null
  echo "0x1fd41fd8=direct   ; RenderMode=Direct (SteamVR only)"; } > /etc/quest1/qgl_config-steamvr.txt
ENV='Environment=HOME=/home/steamos USER=steamos XDG_RUNTIME_DIR=/run/user/1000 DISPLAY=:1
Environment=DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus'

cat > /etc/systemd/system/quest1-steamvr.service <<EOF
[Unit]
Description=SteamVR (Frame mode: vrserver + vrcompositor with driver_quest1)
Requires=monado.service
Wants=steam.service quest1-vrsession.service quest1-frame-dashboard.service
After=monado.service xvfb.service steam.service
StartLimitIntervalSec=120
StartLimitBurst=5

[Service]
User=steamos
$ENV
Environment=QUEST1_COMPAT_SPIRV=
ExecStartPre=+/usr/bin/install -d -o steamos -g steamos -m 700 /run/user/1000
ExecStartPre=+/usr/local/sbin/quest1-frame-settings
ExecStartPre=/bin/sh -c 'rm -f /home/steamos/.local/share/Steam/logs/vr*.txt'
# SteamVR's own qgl_config.txt (written above): the Adreno blob renders vrcompositor's passes straight to memory
BindReadOnlyPaths=-/etc/quest1/qgl_config-steamvr.txt:/data/vendor/gpu/qgl_config.txt
# what SteamVR's setcap'd launcher gives it on desktop Linux: vrcompositor's RenderThread and SignalThread run
# realtime (SCHED_RR). Its running start leaves the render thread ~4.4 ms before the vblank, so preemptions cost
# frames. Monado's warp is unaffected (late 0, wake max < 0.1 ms, 2026-11-08). The layer still drops its global
# GPU priority request: on Monado's kgsl ring, the warp could no longer preempt it.
AmbientCapabilities=CAP_SYS_NICE
ExecStart=/usr/local/bin/steamvr-q1 vrserver --keepalive
# vrcompositor, vrwebhelpers etc. are vrserver's children: stopping the unit stops all of SteamVR
KillMode=control-group
TimeoutStopSec=15
# Valve's shared memory left behind by SteamVR's processes (q1-shmclean, holo-steam-session.sh)
ExecStopPost=-+/usr/local/sbin/q1-shmclean
# vrserver also quits (exit 0) when Steam shuts down or crashes; Steam comes back by itself, SteamVR
# must too or the headset stays black (2026-11-02, a stream that crashed Steam)
Restart=always
RestartSec=5

[Install]
WantedBy=multi-user.target
EOF

cat > /etc/systemd/system/quest1-vrsession.service <<EOF
[Unit]
Description=SteamVR keep-alive client (vrcmd --waitforquit)
Requires=quest1-steamvr.service
After=quest1-steamvr.service
PartOf=quest1-steamvr.service

[Service]
User=steamos
$ENV
ExecStartPre=/bin/sleep 8
ExecStart=/usr/local/bin/steamvr-q1 vrcmd --waitforquit
# vrcmd stops at once with "Hmd Not Found" (108) when the driver has no headset yet (Monado or the tracking not up:
# the first outside install, 2026-11-21): try again; it ends with 0 when SteamVR quits, and stays stopped then
Restart=on-failure
RestartSec=10

[Install]
WantedBy=quest1-steamvr.service
EOF

# vrdashboard does not restart its vrwebhelper (the dashboard's web UI) when that dies: it asserts "stalled cross-thread
# pipe" and the dashboard stayed gone (user, 2026-11-05). vrserver starts a new vrdashboard when it is missing (seen
# 2026-11-07, in its own cgroup), so the unit runs this watcher: it starts vrdashboard, and ends any vrdashboard left
# without a vrwebhelper, then opens the new dashboard.
mkdir -p /usr/local/lib/holo
cat > /usr/local/lib/holo/vrdashboard-run <<'EOW'
#!/bin/sh
/usr/local/bin/steamvr-q1 vrdashboard &
alive() { [ -n "$1" ] && [ "$(cat /proc/$1/comm 2>/dev/null)" = "$2" ]; }
seen=; d=; w=
while :; do
	sleep 5
	# the two are looked up again only once the one found before is gone: a pgrep is 50 ms of CPU (600 tasks)
	alive "$d" vrdashboard || d=$(pgrep -u steamos -x vrdashboard | head -1)
	[ -n "$d" ] && { alive "$w" vrwebhelper || w=$(pgrep -u steamos -x vrwebhelper | head -1); }
	if [ -z "$d" ]; then
		seen=
	elif [ -n "$w" ]; then
		seen=$d
	elif [ "$seen" = "$d" ]; then
		echo "vrdashboard-run: the dashboard's vrwebhelper is gone: ending vrdashboard $d (vrserver starts a new one)"
		kill $d; sleep 3; kill -9 $d 2>/dev/null
		seen=; d=
		(sleep 30; LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64 timeout 20 /usr/local/bin/vrdash show) &
	fi
done
EOW
chmod 755 /usr/local/lib/holo/vrdashboard-run

cat > /etc/systemd/system/quest1-frame-dashboard.service <<EOF
[Unit]
Description=SteamVR dashboard process (Steam's VR UI as main panel), opened at start
Requires=quest1-steamvr.service
After=quest1-steamvr.service quest1-vrsession.service
PartOf=quest1-steamvr.service
StartLimitIntervalSec=300
StartLimitBurst=5

[Service]
User=steamos
$ENV
Nice=5
# vrcompositor must be up first
ExecStartPre=/bin/sh -c 'for i in \$(seq 1 30); do pgrep -u steamos -x vrcompositor >/dev/null && exit 0; sleep 2; done; exit 1'
ExecStartPre=/bin/sleep 5
ExecStart=/usr/local/lib/holo/vrdashboard-run
ExecStartPost=-/bin/sh -c 'sleep 25; LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64 timeout 20 /usr/local/bin/vrdash show'
Restart=on-failure
RestartSec=3

[Install]
WantedBy=quest1-steamvr.service
EOF

# --- power menu / power button ---------------------------------------------------------------------
mkdir -p /etc/polkit-1/rules.d
cat > /etc/polkit-1/rules.d/50-quest1-power.rules <<'EOF'
// Frame mode: Steam and SteamVR (user steamos, no seat session) may power off, reboot and "suspend"
// (suspend is replaced by quest1-standby, see systemd-suspend.service.d/quest1-standby.conf).
// Steam's network settings need NetworkManager's actions too (Wi-Fi scan, connect, forget), its
// first-run setup the time zone and hostname ones. Discover needs Flatpak's system actions (on SteamOS the
// user is in wheel with an active seat session, which flatpak's own rule asks for): without them the
// Flathub catalogue is never deployed ("DeployAppstream not allowed") and Discover finds no apps.
polkit.addRule(function(action, subject) {
	if (subject.user != "steamos")
		return polkit.Result.NOT_HANDLED;
	if (/^org\.freedesktop\.login1\.(power-off|reboot|suspend)(-multiple-sessions|-ignore-inhibit)?$/.test(action.id))
		return polkit.Result.YES;
	if (/^org\.freedesktop\.(NetworkManager\.|timedate1\.|hostname1\.|locale1\.)/.test(action.id))
		return polkit.Result.YES;
	if (/^org\.freedesktop\.Flatpak\./.test(action.id) && action.id != "org.freedesktop.Flatpak.override-parental-controls")
		return polkit.Result.YES;
	return polkit.Result.NOT_HANDLED;
});
EOF

cat > /usr/local/sbin/quest1-standby <<'EOF'
#!/usr/bin/python3
# Steam's "Sleep" on the Quest 1 (replaces systemd-suspend.service's ExecStart). While this runs:
#  - logind has sent PrepareForSleep(true) (SteamVR's vrserver and NetworkManager listen for it) and
#    will send PrepareForSleep(false) when we exit; logind ignores other power actions meanwhile
#  - /run/quest1-standby exists (Monado turns the panels off until wake)
#  - Meta's tracking sleeps (cameras and their LED off): ovrstub's vrpowermanager tells
#    trackingservice SLEEP, then RUNNING on wake
# Then the kernel suspends to RAM (everything frozen, the SoC in its lowest power state) until the
# power button (qpnp_pon KEY_POWER) wakes it. Other wakeups (Wi-Fi, alarms) suspend again. While a
# wakeup source is held (the USB link to a PC holds a800000.ssusb) or the suspend fails, the
# headset stays in this standby awake and retries. Only with /etc/quest1-sleep "deep": on resume
# (2026-11-03) Meta's tracking was lost, the sound gone, the proximity sensor woke the headset while
# worn, and the fan and power LED stayed on. Without it: standby awake.
# QUEST1_STANDBY_MAX (seconds) bounds it.
import os, select, struct, subprocess, sys, time

KEY_POWER, EV_KEY = 116, 1
EVENT = struct.Struct("llHHi")
FLAG = "/run/quest1-standby"
SETTING = "/etc/quest1-sleep"
WAKEUP_SOURCES = "/sys/kernel/debug/wakeup_sources"
SETTLE = 3.0 # panels off and tracking asleep before the first suspend
RETRY = 10.0 # light standby between suspend attempts

def devices():
    out = []
    for ev in sorted(os.listdir("/sys/class/input")):
        try:
            with open(f"/sys/class/input/{ev}/device/name") as f:
                if f.read().strip() == "qpnp_pon" and ev.startswith("event"):
                    out.append(f"/dev/input/{ev}")
        except OSError:
            pass
    return out

def tracking(sig):
    # ovrstub: SIGUSR2 = SLEEP, SIGUSR1 = RUNNING (only when Meta's tracking runs)
    subprocess.run(["systemctl", "kill", "--kill-whom=main", "-s", sig, "android-ovrstub.service"],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def boottime():
    return time.clock_gettime(time.CLOCK_BOOTTIME)

def deep_sleep():
    try:
        with open(SETTING) as f:
            return f.read().strip() == "deep"
    except OSError:
        return False

def held_wakeup_sources():
    # sources active right now (active_since != 0)
    try:
        with open(WAKEUP_SOURCES) as f:
            rows = [l.split() for l in f.readlines()[1:]]
        return [r[0] for r in rows if len(r) > 5 and r[5] != "0"]
    except OSError:
        return []

def suspend():
    # True once the kernel has suspended and resumed, False if it refused (wakeup pending, a driver
    # failed to suspend, tasks failed to freeze)
    try:
        with open("/sys/power/state", "w") as f:
            f.write("mem")
    except OSError as e:
        print(f"quest1-standby: suspend refused: {e.strerror}", flush=True)
        return False
    try:
        with open("/sys/power/pm_wakeup_irq") as f:
            irq = f.read().strip()
    except OSError:
        irq = "?"
    print(f"quest1-standby: resumed (wakeup irq {irq})", flush=True)
    return True

def power_pressed(fds, t0, timeout):
    # waits up to timeout seconds (None: forever) for a power button press
    ready, _, _ = select.select(fds, [], [], timeout)
    pressed = False
    for fd in ready:
        try:
            data = os.read(fd, EVENT.size * 64)
        except BlockingIOError:
            continue
        for off in range(0, len(data) - EVENT.size + 1, EVENT.size):
            _, _, t, code, value = EVENT.unpack_from(data, off)
            # ignore the press that put us to sleep: only presses 1 s after start count
            if t == EV_KEY and code == KEY_POWER and value == 1 and boottime() - t0 > 1.0:
                pressed = True
    return pressed

def main():
    t0 = boottime()
    limit = float(os.environ.get("QUEST1_STANDBY_MAX", "0") or 0)
    with open(FLAG, "w") as f:
        f.write(f"{int(time.time())}\n")
    tracking("SIGUSR2")
    print("quest1-standby: sleeping until the power button is pressed", flush=True)
    fds = [os.open(p, os.O_RDONLY | os.O_NONBLOCK) for p in devices()]
    next_try = t0 + SETTLE
    held_logged = None
    try:
        while True:
            now = boottime()
            if limit > 0 and now - t0 >= limit:
                print("quest1-standby: time limit", flush=True)
                break
            wait = None
            if deep_sleep():
                wait = max(0.0, next_try - now)
            if limit > 0:
                left = limit - (now - t0)
                wait = left if wait is None else min(wait, left)
            if power_pressed(fds, t0, wait):
                break
            if not deep_sleep() or boottime() < next_try:
                continue
            held = held_wakeup_sources()
            if held:
                if held != held_logged:
                    print(f"quest1-standby: not suspending, wakeup sources held: {' '.join(held)}", flush=True)
                    held_logged = held
                next_try = boottime() + RETRY
                continue
            held_logged = None
            if not suspend():
                next_try = boottime() + RETRY
                continue
            # the press that woke the kernel is delivered after resume
            if power_pressed(fds, t0, 1.0):
                break
            next_try = boottime() + 1.0
        print("quest1-standby: power button, waking up", flush=True)
    finally:
        tracking("SIGUSR1")
        try:
            os.unlink(FLAG)
        except OSError:
            pass
    return 0

if __name__ == "__main__":
    sys.exit(main())
EOF
chmod 755 /usr/local/sbin/quest1-standby

mkdir -p /etc/systemd/system/systemd-suspend.service.d
cat > /etc/systemd/system/systemd-suspend.service.d/quest1-standby.conf <<'EOF'
# Frame mode: "Sleep" is a standby, not a kernel suspend (see /usr/local/sbin/quest1-standby)
[Service]
ExecStart=
ExecStart=/usr/local/sbin/quest1-standby
TimeoutStartSec=infinity
EOF

# a stuck shutdown (seen once natively: loop-mounted root) ends in a forced reboot/power off
for t in reboot poweroff; do
	mkdir -p /etc/systemd/system/$t.target.d
	printf '[Unit]\nJobTimeoutSec=90s\nJobTimeoutAction=%s-force\n' $t > /etc/systemd/system/$t.target.d/quest1-timeout.conf
done

mkdir -p /etc/systemd/logind.conf.d
cat > /etc/systemd/logind.conf.d/quest1-power.conf <<'EOF'
# Frame mode: the power button goes to Steam (quest1-powerbutton), as on SteamOS devices.
# (logind's default was an immediate power off on any press of the Quest's power key.)
[Login]
HandlePowerKey=ignore
HandlePowerKeyLongPress=ignore
EOF

cat > /usr/local/sbin/quest1-powerbutton <<'EOF'
#!/usr/bin/python3
# The power button for Steam, like SteamOS's power button daemon: a short press sends
# steam://shortpowerpress (Steam goes to sleep), holding it for 1 s sends steam://longpowerpress
# (Steam's power menu). The press that wakes the headset from quest1-standby is not forwarded.
import os, select, struct, subprocess, sys, time

KEY_POWER, EV_KEY = 116, 1
EVENT = struct.Struct("llHHi")
STANDBY = "/run/quest1-standby"
LONG = 1.0

def devices():
    out = []
    for ev in sorted(os.listdir("/sys/class/input")):
        try:
            with open(f"/sys/class/input/{ev}/device/name") as f:
                if f.read().strip() == "qpnp_pon" and ev.startswith("event"):
                    out.append(f"/dev/input/{ev}")
        except OSError:
            pass
    return out

def steam(url):
    print(f"quest1-powerbutton: {url}", flush=True)
    subprocess.Popen(["/usr/bin/steam", "-ifrunning", url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def main():
    fds = [os.open(p, os.O_RDONLY | os.O_NONBLOCK) for p in devices()]
    if not fds:
        print("quest1-powerbutton: no qpnp_pon input device", flush=True)
        return 1
    down = None        # monotonic time of the current press, None when released
    skip = False       # the current press woke the headset, or already sent its long press
    standby_seen = 0.0 # last time the standby flag was seen
    while True:
        now = time.monotonic()
        if os.path.exists(STANDBY):
            standby_seen = now
        if down is not None and not skip and now - down >= LONG:
            steam("steam://longpowerpress")
            skip = True
        ready, _, _ = select.select(fds, [], [], 0.1)
        for fd in ready:
            try:
                data = os.read(fd, EVENT.size * 64)
            except BlockingIOError:
                continue
            for off in range(0, len(data) - EVENT.size + 1, EVENT.size):
                _, _, t, code, value = EVENT.unpack_from(data, off)
                if t != EV_KEY or code != KEY_POWER:
                    continue
                now = time.monotonic()
                if value == 1:
                    down = now
                    skip = os.path.exists(STANDBY) or now - standby_seen < 1.0
                elif value == 0 and down is not None:
                    if not skip and now - down < LONG:
                        steam("steam://shortpowerpress")
                    down = None

if __name__ == "__main__":
    sys.exit(main())
EOF
chmod 755 /usr/local/sbin/quest1-powerbutton

cat > /etc/systemd/system/quest1-powerbutton.service <<'EOF'
[Unit]
Description=Quest 1 power button -> Steam (short press: sleep, long press: power menu)
Wants=steam.service
After=steam.service

[Service]
User=steamos
SupplementaryGroups=input
Environment=HOME=/home/steamos
# At some boots udev's helpers hang for 3 min and are killed (libinput-device-group on event0 = qpnp_pon, the power
# key; scsi_id on UFS LUNs), and udev never gives those nodes their group: root 0600, this daemon failed on
# PermissionError and restarted every 2 s for the whole boot (2026-11-08). Give the event nodes what udev's default
# rules give them (group input, 0660).
ExecStartPre=+/bin/sh -c 'for e in /dev/input/event*; do [ "$(stat -c %%G "$e")" = input ] || { chgrp input "$e"; chmod 660 "$e"; }; done'
ExecStart=/usr/local/sbin/quest1-powerbutton
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF

# --- control script --------------------------------------------------------------------------------
cat > /usr/local/sbin/quest1-frame <<'EOF'
#!/bin/sh
# quest1-frame start|stop|restart|status: the Frame-mode SteamVR units (Steam and Monado untouched).
# Restarts that others may be relying on should go through /root/q1restart.sh while developing.
U="quest1-steamvr.service quest1-vrsession.service quest1-frame-dashboard.service"
case "$1" in
start)   systemctl start quest1-steamvr.service ;;
stop)    systemctl stop $U ;;
restart) systemctl stop $U; pkill -x vrcompositor; pkill -x vrserver; sleep 2; systemctl start quest1-steamvr.service ;;
status)  systemctl --no-pager status $U | grep -E "^.? quest1|Active:" ;;
*) echo "usage: quest1-frame start|stop|restart|status" >&2; exit 1 ;;
esac
EOF
chmod 755 /usr/local/sbin/quest1-frame

systemctl daemon-reload
systemctl enable $UNITS
systemctl disable $OLD 2>/dev/null || true
echo "Frame mode installed. logind picks up the power key settings at its next start (boot, or"
echo "systemctl restart systemd-logind); SteamVR starts at boot, or now with: quest1-frame start"
