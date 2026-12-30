#!/bin/sh
# "Frame mode" on the native Quest 1: boot straight into Steam's VR shell like the Steam Frame, with
# the Frame's dashboard settings and system power actions. See docs/frame-mode.md.
#   quest1-steamvr.service     SteamVR (vrserver + compositor) as steamos once Monado runs; before
#                              starting it applies the Frame dashboard settings (quest1-frame-settings)
#   quest1-vrsession.service   keep-alive OpenVR client (vrcmd --waitforquit), as vrstart.sh does
#   quest1-frame-dashboard.service  vrdashboard (SteamVR's dashboard process: power menu, systemui),
#                              then opens the dashboard (Steam's VR UI is the main panel)
#   power: logind lets steamos power off / reboot / "suspend" (polkit); suspend is replaced by
#   quest1-standby (SteamVR gets PrepareForSleep, /run/quest1-standby is set, a power button press
#   wakes; a kernel suspend to RAM by default, docs/sleep.md); quest1-powerbutton.service hands the power button to Steam like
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
UNITS="quest1-steamvr.service quest1-vrsession.service quest1-frame-dashboard.service quest1-powerbutton.service
	quest1-radios.service"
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
		/etc/systemd/system/quest1-radios.service \
		/etc/systemd/system/systemd-suspend.service.d/quest1-standby.conf \
		/etc/systemd/system/reboot.target.d/quest1-timeout.conf \
		/etc/systemd/system/poweroff.target.d/quest1-timeout.conf \
		/etc/systemd/logind.conf.d/quest1-power.conf /etc/polkit-1/rules.d/50-quest1-power.rules \
		/usr/local/sbin/quest1-frame-settings /usr/local/sbin/quest1-standby /usr/local/sbin/quest1-frame \
		/etc/quest1/qgl_config-steamvr.txt \
		/usr/local/sbin/quest1-powerbutton /usr/local/sbin/quest1-wait-steam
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
PATHS = "/home/steamos/.config/openvr/openvrpaths.vrpath"
LOGS = "/tmp/steamvr/logs"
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
        # The panels' own rate, or another one they take when it was chosen (refresh_rate, below).
        # SteamVR's default is 90: it asked for 90 Hz whenever no VR app ran and for the rate
        # Steam Link VR has for itself (below) as a stream started, and each time answered itself that the display mode
        # cannot change, which put "SteamVR must be restarted" in its settings (issue #157). The two are the same now.
        "preferredRefreshRate": 71.816925048828125,
    },
    "vrlink.client": {
        "preferredRefreshRate": 71.816925048828125,  # as its first stream writes it, from driver_quest1's
    },
}
# The port's own choices (driver selection, Adreno 540 performance), set only where the key is absent:
# a value the user changes in SteamVR's settings stays. Looks (colors, background, tint) are left to the user.
PORT = {
    # the laser works on the dashboard's windows that were taken out of it (SteamVR's default is off; the owner, 2026-12-26)
    "dashboard": {"inputCaptureEnabled": True},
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

# What a new installation starts with, written once: a value put back to SteamVR's default leaves the file, and must not come back
FIRST = {
    "camera": {"roomView": 2, "roomViewStyle": 4},  # the room view on, opaque video (the user, 2026-12-23)
    # SteamVR's default hides everything behind its grey when the tracking is not sure (a flash of grey as it starts): the user had it
    # off on the first installation, by hand, and it was back with the new one (2026-12-23)
    "steamvr": {"forceFadeOnBadTracking": False},
}


PANEL = "/sys/class/graphics/fb0/msm_fb_panel_info"
TRIAL = "/var/lib/q1-refresh/trial"  # Monado's (quest1_refresh.h): a session ended before the rate it names had been worn for long


def refresh_rate(chosen):
    """The rate SteamVR and its streams start at: the one chosen (SteamVR's refresh rate setting) if the panels take it and if it is
    not the one that a session ended on trial with, else 72. The file stays until that rate has been worn: until 2026-12-24 it held
    back every rate, so with 104 tried for a moment, 90 was put back to 72 at each start."""
    try:
        with open(PANEL) as f:
            info = dict(line.strip().split("=", 1) for line in f if "=" in line)
        names = []
        if info.get("dyn_fps_en") == "1":
            names = [60] * (0 < int(info.get("min_fps", 0)) <= 60) + [hz for hz in (80, 90) if int(info.get("max_fps", 0)) >= hz]
            names += [104] * (info.get("power_on_fps") == "104")
    except (OSError, ValueError):
        names = []
    try:
        with open(TRIAL) as f:
            tried = f.read().strip()
    except FileNotFoundError:
        tried = None
    except (OSError, ValueError):
        tried = ""
    if isinstance(chosen, (int, float)) and tried != "":  # (empty: cut by the power-off, it may be any)
        for name in names:
            if abs(chosen - name) < 1 and tried != str(name):
                exact = name * 1000 / (13.924 * 72)  # q1d_real_period_ns: vrcompositor takes a rate within 0.1 Hz of it
                return chosen if abs(chosen - exact) < 0.09 else round(exact, 3)
    return FRAME["steamvr"]["preferredRefreshRate"]


def logs_in_memory(paths, logs, owner):
    """SteamVR's logs and its clients' (Steam's, vrlink's, ours) go to memory: vrcompositor's render thread writes some of
    them itself, and on the disk one line waited 425 ms for the file system's journal with little memory left (2026-12-22,
    docs/performance.md). ~2 MB; SteamVR's start drops those of the time before (quest1-steamvr.service)."""
    for d in (os.path.dirname(logs), logs):
        os.makedirs(d, exist_ok=True)
        os.chown(d, owner.st_uid, owner.st_gid)
    try:
        with open(paths) as f:
            d = json.load(f)
    except (OSError, ValueError):
        return
    if d.get("log") == [logs]:
        return
    d["log"] = [logs]
    st = os.stat(paths)
    with open(paths + ".tmp", "w", newline="\n") as f:
        json.dump(d, f, indent="\t")
    os.chown(paths + ".tmp", st.st_uid, st.st_gid)
    os.replace(paths + ".tmp", paths)


ENV = "/run/user/1000/quest1-steamvr.env"


def every_frame(d):
    """What quest1-steamvr.service gives vrcompositor: a game's pictures as they come, 1 for each of its frames at most. Left to itself it gives a
    game every second frame only as soon as the GPU is nearly full, and this GPU always is: a heavy song had 48 pictures a second instead of 60,
    with 17 % of the GPU unused (2026-12-28, docs/quest-games.md "Every second frame"). SteamVR's own switches for it change nothing here. The
    variable goes before the limits that somebody chose for a game in SteamVR's settings too, and is read once: with one there, none."""
    limits = [s for s in d.values() if isinstance(s, dict) and any(isinstance(s.get(k), (int, float)) and s[k] > 0
                                                                  for k in ("framesToThrottle", "additionalFramesToPredict"))]
    return "" if limits else "__STEAMVR_OVERRIDE_PPF=1\n"


def main():
    was = None
    try:
        # On a new headset SteamVR can start before Steam made this folder: nothing was written, and the whole first setup ran without
        # the settings below: an empty power menu (2026-12-27, issue #272, docs/frame-mode.md)
        os.makedirs(os.path.dirname(P), exist_ok=True)
        if os.path.exists(P) and not os.path.exists(P + ".pre-frame"):
            shutil.copy2(P, P + ".pre-frame")
    except OSError as e:
        print("quest1-frame-settings: %s" % e, file=sys.stderr)
    d = {}
    try:
        with open(P) as f:
            d = json.load(f)
        if not isinstance(d, dict):
            raise ValueError("not an object")
        was = json.dumps(d)
    except FileNotFoundError:
        pass
    except ValueError as e:  # cut short by a power loss: SteamVR would never start again
        print("quest1-frame-settings: %s: %s: kept as .bad, starting from the defaults" % (P, e), file=sys.stderr)
        os.replace(P, P + ".bad")
        d = {}
    try:
        with open(ENV, "w") as f:
            f.write(every_frame(d))
    except OSError as e:
        print("quest1-frame-settings: %s" % e, file=sys.stderr)
    new = "driver_quest1" not in d
    for sec, kv in list(PORT.items()) + (list(FIRST.items()) if new else []):
        for k, v in kv.items():
            d.setdefault(sec, {}).setdefault(k, v)
    chosen = d.get("steamvr", {}).get("preferredRefreshRate")
    for sec, kv in FRAME.items():
        d.setdefault(sec, {}).update(kv)
    d["steamvr"]["preferredRefreshRate"] = d["vrlink.client"]["preferredRefreshRate"] = refresh_rate(chosen)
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
    for f in glob.glob("/home/steamos/.local/share/Steam/logs/vrhw_*.vdf") + glob.glob(LOGS + "/vrhw_*.vdf"):
        os.remove(f)
    try:
        logs_in_memory(PATHS, LOGS, os.stat(os.path.dirname(P)))
    except OSError as e:  # logs left where they were: no reason for SteamVR not to start
        print("quest1-frame-settings: logs: %s" % e, file=sys.stderr)
    if json.dumps(d) == was:
        return
    # On a full storage the settings of the last start stay: they are nearly always the same, and without SteamVR nobody could delete a
    # game to make room. This script failed there, and the unit with it, again and again (2026-12-24, by reading)
    tmp = P + ".tmp"
    try:
        with open(tmp, "w", newline="\n") as f:
            json.dump(d, f, indent=3)
        st = os.stat(os.path.dirname(P))
        os.chown(tmp, st.st_uid, st.st_gid)
        os.replace(tmp, P)
    except OSError as e:
        print("quest1-frame-settings: %s: the settings stay as they were" % e, file=sys.stderr)
        try:
            os.remove(tmp)
        except OSError:
            pass

if __name__ == "__main__":
    sys.exit(main())
EOF
chmod 755 /usr/local/sbin/quest1-frame-settings

# --- SteamVR at boot ------------------------------------------------------------------------------
# The Adreno blob renders vrcompositor's passes straight to memory (RenderMode=Direct, its "sysmem"; the Frame sets
# TU_DEBUG=sysmem for vrcompositor the same way): with ~40 small render passes a frame, the tiled path's per-pass
# loads and stores cost a third of its GPU time (docs/direct-scanout.md). SteamVR and Monado alone see this qgl_config.txt
# (bound over the system's in their units): the system's, plus that key (hashed name, docs/adreno-vk-extensions.md).
# Written here, not when the unit starts: there the bind would make the command read the very file it writes.
# Not for Steam's CEF: tried on steam.service (2026-11-08), a GPU page fault in steamwebhelper, then the headset froze.
mkdir -p /etc/quest1
{ grep -v "RenderMode" /data/vendor/gpu/qgl_config.txt 2>/dev/null
  echo "0x1fd41fd8=direct   ; RenderMode=Direct (SteamVR and Monado only)"; } > /etc/quest1/qgl_config-steamvr.txt
ENV='Environment=HOME=/home/steamos USER=steamos XDG_RUNTIME_DIR=/run/user/1000 DISPLAY=:1
Environment=DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus'

cat > /etc/systemd/system/quest1-steamvr.service <<EOF
[Unit]
Description=SteamVR (Frame mode: vrserver + vrcompositor with driver_quest1)
Requires=monado.service
Wants=steam.service quest1-vrsession.service quest1-frame-dashboard.service
After=monado.service xvfb.service steam.service
# never given up: five starts in two minutes was the limit, and past it the headset stayed black until a reboot
# (2026-12-22, Steam's shared memory broken by a crash: vrserver died at once, three times, then again with the next Steam)
StartLimitIntervalSec=0

[Service]
User=steamos
$ENV
Environment=QUEST1_COMPAT_SPIRV=
# quest1-frame-settings (below) writes it before each start: every_frame
EnvironmentFile=-/run/user/1000/quest1-steamvr.env
ExecStartPre=+/usr/bin/install -d -o steamos -g steamos -m 700 /run/user/1000
# A vrserver that another program started: SteamVR's client library starts one for whoever asks while there is none, from the time between
# a stop and this start. It has no headset (none of the driver's surroundings), stays for ever, and this unit's own ended at once beside it,
# 850 times in seven minutes: a black headset until a reboot (2026-12-24). None is this unit's before its start
ExecStartPre=-+/usr/bin/pkill -KILL -x vrserver
# as steamos: all it writes is the user's, and as root it followed the links that any of the user's programs could put there
ExecStartPre=/usr/local/sbin/quest1-frame-settings
ExecStartPre=/bin/sh -c 'rm -f /home/steamos/.local/share/Steam/logs/vr*.txt /tmp/steamvr/logs/vr*.txt'
# SteamVR's own qgl_config.txt (written above): the Adreno blob renders vrcompositor's passes straight to memory
BindReadOnlyPaths=-/etc/quest1/qgl_config-steamvr.txt:/data/vendor/gpu/qgl_config.txt
# what SteamVR's setcap'd launcher gives it on desktop Linux: vrcompositor's RenderThread and SignalThread run
# realtime (SCHED_RR). Its running start leaves the render thread ~4.4 ms before the vblank, so preemptions cost
# frames. Monado's warp is unaffected (late 0, wake max < 0.1 ms, 2026-11-08). The layer still drops its global
# GPU priority request: on Monado's kgsl ring, the warp could no longer preempt it.
AmbientCapabilities=CAP_SYS_NICE
ExecStart=/usr/local/bin/steamvr-q1 vrserver --keepalive
# vrcompositor's render thread, real-time, asks vrserver questions and waits for each answer: ~100 when a controller
# first appears (its parts, their files), during a frame. vrserver is a normal process, in line on the big cores behind
# Steam and the stream. Its scheduling group (the kernel's autogroup, one a session: its own) gets the weight of nice
# -10. First controllers during a stream with the dashboard open: the picture held 179 and 193 ms before, 85 and 87
# after, the questions 213 and 223 ms in all before, 107 and 81 after (2026-12-22, docs/performance.md).
# Type=exec: the command runs once the process has its own session, and so its own group. With the default type it came
# before that in one boot of four, and weighed systemd's group instead
Type=exec
ExecStartPost=-+/bin/sh -c 'echo -10 > /proc/\$MAINPID/autogroup'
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

# vrserver calls StartVRDashboard shortly after vrcmd connects. Calling it while Steam
# starts can make Steam quit cleanly and start over (#1, docs/performance.md).
cat > /usr/local/sbin/quest1-wait-steam <<'EOF'
#!/bin/sh
# 2026-12-21: what must be over is the UI's own start after the login ("SteamApp
# Init - After Login total time", in its JavaScript log): Steam quits when VR
# connects in the middle of it. It came ~1 s after Steam's "System startup time",
# waited for here before, as long as the Wi-Fi was slow: Steam then had its login
# last. With the network 4 s earlier that line came 3 s before the UI was done,
# and Steam quit. Without a login there is no such line: LOGIN_MS after the
# startup time then.
# Keep the driver/Monado minimum (otherwise vrcmd can exit with Hmd Not Found).
LOGS=/home/steamos/.local/share/Steam/logs
UI_LOG=$LOGS/webhelper_js.txt
UI_MARK='SteamApp Init - After Login total time'
LOG=$LOGS/console_log.txt
MARK='^\[[0-9-]* [0-9:]*\] System startup time: [0-9]'
MIN_MS=8000
LOGIN_MS=5000
MAX_MS=20000
# Nobody is logged in: neither line ever comes. Steam waits for SteamVR there (steam-q1). That is the first-boot setup, and every
# start after it until the login: the setup restarts the headset before it asks for one (2026-12-23).
SETUP=/etc/steamos-oobe-image
USERS=/home/steamos/.local/share/Steam/config/loginusers.vdf
# Steam can correct the wall clock during boot. Only log timestamps use it.
now_ms() {
	read -r up rest < /proc/uptime
	# /proc/uptime has two fractional digits. Strip the leading zero
	# so the shell never interprets 08 or 09 as octal.
	cs=${up#*.}
	echo $((${up%.*} * 1000 + ${cs#0} * 10))
}
t0=$(now_ms)
steam_start=$(systemctl show --timestamp=unix -p ActiveEnterTimestamp --value steam.service 2>/dev/null)
steam_start=${steam_start#@}
case "$steam_start" in ''|*[!0-9]*) steam_start= ;; esac
if [ -e "$SETUP" ] || ! grep -qs '"AccountName"' "$USERS"; then steam_start=; fi
# The last line of log $1 with mark $2 is of this run of Steam. (The end of the
# log only: they grow to 8 MB, and Steam may create, truncate or rotate them.)
of_this_run() {
	ts=$(tail -c 400000 "$1" 2>/dev/null | grep -a "$2" | tail -n 1 | sed -n 's/^\[\([0-9-]* [0-9:]*\)\].*/\1/p')
	[ -n "$ts" ] || return 1
	t=$(date -d "$ts" +%s 2>/dev/null) || return 1
	[ "$t" -ge "$steam_start" ]
}
started=
last=
deadline=$((t0 + MAX_MS))
while [ -n "$steam_start" ] && [ "$(now_ms)" -lt "$deadline" ]; do
	# Snapshot before reading so a concurrent append is seen on this pass or the next.
	state=$(stat -c '%i:%s:%y' "$UI_LOG" "$LOG" 2>/dev/null)
	if [ "$state" != "$last" ]; then
		last=$state
		of_this_run "$UI_LOG" "$UI_MARK" && break
		[ -z "$started" ] && of_this_run "$LOG" "$MARK" && started=$(now_ms)
	fi
	[ -n "$started" ] && [ $(($(now_ms) - started)) -ge "$LOGIN_MS" ] && break
	sleep 0.2
done
left=$((MIN_MS - ($(now_ms) - t0)))
if [ "$left" -gt 0 ]; then
	sleep "$(printf '%d.%03d' $((left / 1000)) $((left % 1000)))"
fi
exit 0
EOF
chmod 755 /usr/local/sbin/quest1-wait-steam

cat > /etc/systemd/system/quest1-vrsession.service <<EOF
[Unit]
Description=SteamVR keep-alive client (vrcmd --waitforquit)
Requires=quest1-steamvr.service
After=quest1-steamvr.service
PartOf=quest1-steamvr.service

[Service]
User=steamos
$ENV
ExecStartPre=/usr/local/sbin/quest1-wait-steam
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
alive() { [ -n "$1" ] && read -r comm 2>/dev/null < "/proc/$1/comm" && [ "$comm" = "$2" ]; }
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
		kill "$d"; sleep 3; alive "$d" vrdashboard && kill -9 "$d" 2>/dev/null
		seen=; d=
		(sleep 3; LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64 timeout 50 /usr/local/bin/vrdash show --wait 45) &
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
# as SteamVR above: never given up
StartLimitIntervalSec=0

[Service]
User=steamos
$ENV
Nice=5
# SteamVR's web processes (vrwebhelper) get a cgroup of their own, limited while the dashboard is hidden so that the
# kernel compresses their memory first (q1-memguard, src/memguard/q1_webtrim.h); vrdashboard stays in "main", never
# limited (2026-12-21)
Delegate=memory
DelegateSubgroup=main
# 60 s compositor wait and 45 s overlay wait must fit on a slow boot.
TimeoutStartSec=120
# vrcompositor must be up first; checked twice a second, for 60 s at most. Nothing more: a fixed 5 s to settle followed
# until 2026-12-21, the longest wait between Steam's start and the dashboard at each boot
ExecStartPre=/bin/sh -c 'for i in \$(seq 1 120); do pgrep -u steamos -x vrcompositor >/dev/null && exit 0; sleep 0.5; done; exit 1'
ExecStart=/usr/local/lib/holo/vrdashboard-run
# opened as soon as Steam's VR page has its overlay and the dashboard takes the call, at the latest 40 s after
# vrdashboard started (was a fixed 25 s, then up to 20 s more; vrdash.cpp, 2026-12-10)
ExecStartPost=-/bin/sh -c 'LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64 timeout 45 /usr/local/bin/vrdash show --wait 40'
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
#  - /run/quest1-standby exists (Monado turns the panels off until wake, q1-led turns the LED off)
#  - Meta's tracking sleeps (cameras and their LED off): ovrstub's vrpowermanager tells
#    trackingservice SLEEP, then RUNNING on wake
# Then the kernel suspends to RAM (everything frozen, the SoC in its lowest power state) until the power button
# (qpnp_pon KEY_POWER) or the headset put on (proximity, a setting) wakes it. While a PC holds the USB port awake (a
# wakeup source the kernel refuses to suspend with), the awake standby instead, and the suspend once it is unplugged.
# In both: Meta's stack stopped (controllers off), Bluetooth off, the Wi-Fi connected in power save for 10 min then
# off, the user's apps frozen, the power LED off unless charging (q1-led: red, orange, green), the fan off while cool.
#
# /etc/quest1-sleep (optional): words and key=value pairs, e.g.
#     check=1800 lowbat=5 stack=stop wifi=600
#   awake       never the kernel suspend (`quest1-standby --disable`; `deep`, which older versions wrote, is the default)
#   check=S     wake by the RTC every S seconds (default 1800, 0: never) to read the battery (more often near the
#               power-off level, and every 5 min while charging for the LED's colour)
#   lowbat=P    powering off at P % or less on that check, when not charging (default 5, 0: never). A suspended
#               headset that runs flat dies in the middle of a write to the loop-mounted root. Put to sleep at P % or
#               less: at 2 %, or after 10 min asleep.
#   wifi=S      the Wi-Fi stays connected (power save) for S seconds asleep, then its radio is off (default 600; 0: it
#               stays connected)
#   stack=stop  stop Meta's tracking stack before the suspend and start it again after (default); stack=keep leaves
#               it running. 2026-12-15: the kernel's SyncBoss driver stops its SPI stream on suspend and starts it
#               again on resume under the clients that still hold it; that is the "head spinning" of the first
#               attempt (2026-11-03). With the sensors HAL stopped, the MCU sleeps with the stream closed, the
#               proximity wake is off, and nothing is left to confuse. Not yet run on the headset.
#
# What a suspend needs, and what is done about it (docs/sleep.md):
#  - tracking: stopped before, `holo-android-tracking wake` after (detached: it takes ~15 s, the panels do not wait)
#  - sound: the CM7104 codec loses its regulators and firmware in suspend (the kernel reloads the firmware after
#    resume, but not the mixer): `holo-audio start` again after, detached
#  - fan: /sys/class/hwmon/*/standby (kernel/fan-standby.patch) keeps it off while the SoC is cool
#  - spurious wakeups (the MCU, the charger, the modem, the RTC): suspend again at once; only the power button ends it
# Every session appends one line to the sleep log (/userdata/quest1-sleep.log, else /var/log): length, how long the
# CPUs were awake, wakeups by kind, battery before and after. `quest1-standby --report` prints it with the kernel's
# own counters. QUEST1_STANDBY_MAX (seconds) bounds the whole session.
import fcntl, glob, os, re, select, struct, subprocess, sys, threading, time

KEY_POWER, EV_KEY = 116, 1
EVENT = struct.Struct("llHHi")
FLAG = "/run/quest1-standby"
SETTING = "/etc/quest1-sleep"
LOCK = "/run/quest1-sleep.lock"
WAKEUP_SOURCES = "/sys/kernel/debug/wakeup_sources"
SUSPEND_STATS = "/sys/kernel/debug/suspend_stats"
RPM_STATS = "/sys/kernel/debug/rpm_stats"
PSY = "/sys/class/power_supply"
RTC = "/sys/class/rtc/rtc0"
RTC_DEV = "/dev/rtc0"
RTC_WKALRM = struct.Struct("<BB2x9i") # struct rtc_wkalrm: enabled, pending, struct rtc_time
RTC_WKALM_SET = 0x4028700F # _IOW('p', 0x0f, struct rtc_wkalrm)
PCMS = ("/proc/asound/card0/pcm0p/sub0/status", "/proc/asound/card0/pcm0c/sub0/status") # PipeWire's (holo-audio.sh)
PCM_DEVS = ("/dev/snd/pcmC0D0p", "/dev/snd/pcmC0D0c")
PCM_MODE, PCM_SHUT = 0o660, 0o600 # root:audio, as udev makes them; shut to PipeWire's user
SOUND_NODES = (("sink", "quest1-output"), ("source", "quest1-mic"))
SETTLE = 3.0 # panels off and tracking asleep before the first suspend
RETRY = 10.0 # light standby between suspend attempts when something holds the system awake
SOON = 1.0 # ... when the kernel refused for a wakeup that was pending: it is gone in a moment
SOON_TRIES = 10 # ... and for as many tries when something else than the USB port is held (the MCU's, 2 s after its stop)
PRESS_WAIT = 1.0 # the press that woke the kernel is delivered this long after resume at the latest
PRESS_QUICK = 0.3 # ... after a wakeup whose name says it was something else (a wrong guess costs one more press)
STORM = (20, 60.0) # this many non-button wakeups within this many seconds: wait RETRY before the next suspend
CHARGING_CHECK = 300.0 # while charging: a battery check (and the LED's colour, painted by q1-led) every 5 min
CHARGING_SHOW = 1.0 # ... awake this long for q1-led to paint it
LOW_CHECK = 120.0 # near the power-off level
LOW_START_FLOOR, LOW_START_GRACE = 2, 600.0 # put to sleep at the power-off level: off at 2 %, or after 10 min
RADIOS = "/var/lib/quest1-sleep-radios" # the radios a sleep turned off (radios_note)
FREEZER = "/run/q1freeze" # a cgroup v1 freezer hierarchy (freeze_apps)
FREEZE_UNITS = ("steam.service", "quest1-steamvr.service", "quest1-vrsession.service", "quest1-frame-dashboard.service",
                "quest1-apps.service") # with the user's session: the apps frozen while asleep
# The user's sound server stays awake: q1-chargesound plays the charging sound while the headset sleeps (Horizon OS
# does). Idle, with its clients frozen, it does nothing. WirePlumber links the sound's stream, over the session bus.
# xdg-desktop-portal too: a PipeWire client's module-rt asks it for realtime (its Realtime portal), and with the portal
# frozen pw-play played its sound, then hung for good on its exit, holding the wake lock (2026-12-16, on a PC's USB).
KEEP_USER_UNITS = ("pipewire.service", "pipewire-pulse.service", "wireplumber.service", "dbus-broker.service",
                   "xdg-desktop-portal.service")
VRSETTINGS = "/home/steamos/.local/share/Steam/config/steamvr.vrsettings"
POWERSTATE = "/dev/syncboss_powerstate0"
BT_UART = "/sys/class/tty/ttyHS0/device" # the Bluetooth chip's UART (msm_serial_hs), held by btattach
BT_UART_AUTO = "uart" # in bt_block()'s list: its runtime PM was put back to auto
BT_POWERED = "powered" # in bt_block()'s list: the adapter was on in BlueZ (Steam's Bluetooth switch)
SB_STREAM = "/dev/syncboss0" # an open handle makes the MCU stream, and tell the proximity state
SB_MSG = struct.Struct("<BBBII") # syncboss_driver_message: header version, length, from driver, type, data
SB_POWERSTATE, SB_SYSTEM_UP, SB_PROX_ON, SB_PROX_OFF = 2, 0, 2, 3
PROX_ASK = 1.5 # seconds the MCU gets to tell the proximity state once streaming
PROX_HANDOVER = 1.5 # seconds Monado gets to open its proximity handle again at the wake
# wakeups that are not the power button (matched on /proc/interrupts' name of the wakeup irq, never seen on the
# headset yet: the sleep log names every irq that woke it, so adjust from there). A press is still looked for, briefly.
NOT_BUTTON = re.compile(r"syncboss|spi\d|wlan|wcnss|cnss|icnss|rtc|alarm|glink|smp2p|modem|adsp", re.I)

def log_path():
    return "/userdata/quest1-sleep.log" if os.path.isdir("/userdata") else "/var/log/quest1-sleep.log"

def say(msg):
    print(f"quest1-standby: {msg}", flush=True)

def record(msg):
    # one line in the sleep log (kept to ~64 kB: the oldest half goes), best effort
    path = log_path()
    try:
        if os.path.getsize(path) > 65536:
            with open(path) as f:
                keep = f.read().splitlines()[-200:]
            with open(path, "w") as f:
                f.write("\n".join(keep) + "\n")
    except OSError:
        pass
    try:
        with open(path, "a") as f:
            f.write(time.strftime("%F %T ") + msg + "\n")
    except OSError:
        pass

def read(path, default=""):
    try:
        # errors="replace": a few debugfs stats files hold binary bytes, and --report read them whole (2026-12-16)
        with open(path, errors="replace") as f:
            return f.read().strip()
    except OSError:
        return default

def read_int(path, default=0):
    try:
        return int(read(path), 0)
    except ValueError:
        return default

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

def settings():
    words = read(SETTING).split()
    cfg = {"deep": True, "check": 1800, "lowbat": 5, "stack": "stop", "wifi": 600}
    for w in words:
        if w in ("deep", "awake"):
            cfg["deep"] = w == "deep"
        elif "=" in w:
            k, _, v = w.partition("=")
            if k in ("check", "lowbat", "wifi"):
                try:
                    cfg[k] = max(0, int(v))
                except ValueError:
                    pass
            elif k == "stack" and v in ("stop", "keep"):
                cfg[k] = v
    return cfg

def held_wakeup_sources():
    # sources active right now (active_since != 0)
    try:
        with open(WAKEUP_SOURCES) as f:
            rows = [l.split() for l in f.readlines()[1:]]
        return [r[0] for r in rows if len(r) > 5 and r[5] != "0"]
    except OSError:
        return []

def wakeup_events():
    # how many events each source has had since the boot
    try:
        with open(WAKEUP_SOURCES) as f:
            return {c[0]: int(c[2]) for c in map(str.split, f.readlines()[1:]) if len(c) > 5 and c[2].isdigit()}
    except OSError:
        return {}

def driver_failures():
    # suspends that a driver failed: the kernel keeps the last one's name for ever, so its name alone says nothing
    return sum(map(int, re.findall(r"^\s*failed_suspend\w*:\s*(\d+)", read(SUSPEND_STATS), re.M)))

def refused_by(before, failures):
    # What refused a suspend: the device whose driver failed, else the wakeup that came while the devices went down
    # (-EBUSY, and the kernel names nothing: #186): its interrupt, and the sources that had an event since `before`.
    s = suspend_stats()
    if driver_failures() > failures and s["last_failed_dev"] != "?":
        return f"{s['last_failed_dev']} {s['last_failed_errno']}"
    irq = read("/sys/power/pm_wakeup_irq")
    now = wakeup_events()
    names = ([irq_name(irq)] if irq not in ("", "0") else []) + sorted(n for n in now if now[n] > before.get(n, 0))
    return f"{'+'.join(names[:4]) or '?'} {s['last_failed_errno']}"

def battery():
    online = any(read_int(f"{PSY}/{n}/online") for n in ("usb", "dc"))
    status = read(f"{PSY}/battery/status")
    return {"cap": read_int(f"{PSY}/battery/capacity", -1), "uah": read_int(f"{PSY}/battery/charge_counter", -1),
            "charging": online or status in ("Charging", "Full")}

def irq_name(irq):
    try:
        with open("/proc/interrupts") as f:
            for line in f:
                head, _, rest = line.partition(":")
                if head.strip() == str(irq):
                    return " ".join(rest.split()[-2:])
    except OSError:
        pass
    return "?"

def suspend_stats():
    # one debugfs file, "name: value" lines; the last failures are listed two by two, the first line not always the newest
    out = {}
    for name in ("success", "fail", "last_failed_dev", "last_failed_errno"):
        m = re.search(rf"^\s*{name}:[ \t]*(\S+)", read(SUSPEND_STATS), re.M)
        out[name] = m.group(1) if m else "?"
    return out

def soc_low():
    # milliseconds the whole SoC has spent in its lowest modes (vlow, vmin) since the boot, counted by its power manager
    return sum(int(ms) for ms in re.findall(r"actual last sleep\(msec\):\s*(\d+)", read(RPM_STATS)))

def suspend():
    # (True, the wakeup's irq) once the kernel has suspended and resumed, (False, what refused) if it refused (wakeup
    # pending, a driver failed to suspend, tasks failed to freeze)
    before, failures = wakeup_events(), driver_failures()
    try:
        with open("/sys/power/state", "w") as f:
            f.write("mem")
    except OSError as e:
        by = refused_by(before, failures)
        say(f"suspend refused: {e.strerror} ({by})")
        return False, by
    irq = read("/sys/power/pm_wakeup_irq", "?")
    say(f"resumed (wakeup irq {irq}: {irq_name(irq)})")
    return True, irq

def power_pressed(fds, t0, timeout):
    # waits up to timeout seconds (None: forever) for a power button press
    ready, _, _ = select.select(fds, [], [], timeout)
    pressed = False
    for fd in ready:
        try:
            data = os.read(fd, EVENT.size * 64)
        except BlockingIOError:
            continue
        if not data:
            return True  # input disappeared: leave standby instead of spinning
        for off in range(0, len(data) - EVENT.size + 1, EVENT.size):
            _, _, t, code, value = EVENT.unpack_from(data, off)
            # ignore the press that put us to sleep: only presses 1 s after start count
            if t == EV_KEY and code == KEY_POWER and value == 1 and boottime() - t0 > 1.0:
                pressed = True
    return pressed

def fan_standby(on):
    # kernel/fan-standby.patch; a kernel without it has no such file and the fan keeps its curve
    for p in glob.glob("/sys/class/hwmon/hwmon*/standby"):
        try:
            with open(p, "w") as f:
                f.write("1" if on else "0")
        except OSError:
            pass

def rtc_alarm(epoch):
    # The RTC's wake alarm at `epoch`, or none (0), through /dev/rtc0. Not sysfs: this PMIC driver (qpnp-rtc.c) registers
    # its clock before it says that it can wake the system, and sysfs then has no wakealarm file. The first version wrote
    # that file: no alarm was ever set, and none of the 53 sleeps in the log until 2026-12-23 was woken by one. The battery
    # was read, and the Wi-Fi turned off, only when something else happened to wake the system.
    tm = time.gmtime(epoch)
    data = RTC_WKALRM.pack(1 if epoch else 0, 0, tm.tm_sec, tm.tm_min, tm.tm_hour, tm.tm_mday, tm.tm_mon - 1,
                           tm.tm_year - 1900, 0, 0, 0)
    fd = os.open(RTC_DEV, os.O_RDONLY)
    try:
        fcntl.ioctl(fd, RTC_WKALM_SET, data)
    finally:
        os.close(fd)

def set_alarm(seconds):
    # the RTC's wake alarm, `seconds` from now; returns the epoch it will fire at, None when there is none
    now = read_int(f"{RTC}/since_epoch", 0)
    if not now:
        return None
    try:
        rtc_alarm(now + seconds)
    except OSError as e:
        say(f"no RTC alarm: {e.strerror}")
        return None
    return now + seconds

def clear_alarm():
    try:
        rtc_alarm(0)
    except OSError:
        pass

def as_user(*cmd, data=None):
    # a client of the user's sound server, which stays awake (KEEP_USER_UNITS)
    try:
        return subprocess.run(["setpriv", "--reuid=1000", "--regid=1000", "--groups=995", "--", "env",
                               "HOME=/home/steamos", "XDG_RUNTIME_DIR=/run/user/1000", *cmd],
                              input=data, capture_output=True, timeout=5).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False

def sound_open():
    return any(read(p, "closed") != "closed" for p in PCMS)

def sound_nodes(suspended):
    for kind, node in SOUND_NODES:
        as_user("pactl", f"suspend-{kind}", node, "1" if suspended else "0")

def sound_close():
    # The sound card's PCMs closed before a suspend. The output runs all the time (silence between sounds, docs/audio.md),
    # and the kernel leaves it running in a suspend (its links have ignore_suspend): the audio DSP went on playing
    # nothing, its clocks kept the SoC's crystal on, and the SoC never reached its lowest modes (#102, 2026-12-23).
    # Their devices are shut to PipeWire's user first: with a game's sound or a microphone in use, PipeWire opens a node
    # that was suspended again at once. The streams wait for the wake. True: sound_back() must follow.
    if not all(os.path.exists(d) for d in PCM_DEVS):
        return False
    for dev in PCM_DEVS:
        os.chmod(dev, PCM_SHUT)
    if sound_open():
        sound_nodes(True)
        end = boottime() + 1.0
        while sound_open() and boottime() < end:
            time.sleep(0.05)
        if sound_open():
            say("audio: the output did not close, the audio DSP stays awake")
    return True

def sound_back():
    # open again: `suspend-sink 0` alone does nothing before something plays, so 0.1 s of silence (as quest1-jack does)
    for dev in PCM_DEVS:
        if os.path.exists(dev):
            os.chmod(dev, PCM_MODE)
    for _ in range(3):
        sound_nodes(False)
        as_user("pacat", "--raw", "--device=quest1-output", data=bytes(19200))
        if sound_open():
            return True
        time.sleep(0.5)
    say("audio: the output did not open again")
    return False

def battery_low(cfg, low_start=False, asleep=0.0):
    # the RTC check: powers off (and returns True) at lowbat % or less when not charging. Put to sleep already at that
    # level (low_start): at LOW_START_FLOOR % or less, or once LOW_START_GRACE seconds asleep (user, 2026-12-16)
    b = battery()
    say(f"battery check: {b['cap']} %{' charging' if b['charging'] else ''}")
    if cfg["lowbat"] <= 0 or b["charging"] or b["cap"] < 0:
        return False
    floor = cfg["lowbat"]
    if low_start and asleep < LOW_START_GRACE:
        floor = min(floor, LOW_START_FLOOR)
    if b["cap"] > floor:
        return False
    say(f"battery at {b['cap']} %, powering off instead of running flat")
    # to PID 1 directly: logind refuses a power-off while this suspend is still running
    subprocess.run(["systemctl", "--no-block", "--job-mode=replace-irreversibly", "start", "poweroff.target"])
    return True

def write(path, value):
    try:
        with open(path, "w") as f:
            f.write(value)
        return True
    except OSError:
        return False

def bt_powered():
    r = subprocess.run(["busctl", "get-property", "org.bluez", "/org/bluez/hci0", "org.bluez.Adapter1", "Powered"],
                       capture_output=True, text=True, timeout=5)
    return r.stdout.strip() == "b true"

def bt_power(on):
    # the adapter on or off through BlueZ; off, the kernel first disconnects every device
    subprocess.run(["busctl", "set-property", "org.bluez", "/org/bluez/hci0", "org.bluez.Adapter1", "Powered", "b",
                    "true" if on else "false"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)

def bt_block():
    # The devices are disconnected first, by turning the adapter off: the rfkill alone closes it under its links, the
    # chip goes on receiving from them and sending over its UART, and the UART refuses every suspend (noirq, -EBUSY). With
    # two WMR controllers on, none of 21 attempts went through (2026-12-19).
    on = False
    try:
        on = bt_powered()
        if on:
            bt_power(False)
    except (OSError, subprocess.SubprocessError) as e:
        say(f"bluetooth: {e}")
    # Bluetooth off while asleep (user, 2026-12-16): the adapter's rfkill (hci0), not bt_power's, which cuts the
    # supplies it shares with the Wi-Fi under the attached UART (docs/bluetooth.md). Returns what it turned off.
    off = []
    for d in sorted(glob.glob("/sys/class/rfkill/rfkill*")):
        name = read(f"{d}/name")
        if read(f"{d}/type") == "bluetooth" and name.startswith("hci") and read(f"{d}/soft") == "0":
            if write(f"{d}/soft", "1"):
                off.append(name)
    # The UART's runtime PM back on while nothing talks on it: quest1-bt keeps its clock on ("on", docs/bluetooth.md),
    # and msm_serial_hs refuses the first suspend attempt of a port left active (noirq: -EBUSY, it forces only the
    # second). Each sleep's first try failed, and the codec's firmware reload in between made the next one 4 s long
    # (2026-12-16: 17 failed for 22 suspends). Suspended 100 ms after its last transfer, the port lets the first through.
    if off and read(f"{BT_UART}/power/control") == "on" and write(f"{BT_UART}/power/control", "auto"):
        off.append(BT_UART_AUTO)
    if on:
        off.append(BT_POWERED)
    return off

def bt_restore(names):
    # the UART's clock on before the adapter talks again
    if BT_UART_AUTO in names:
        write(f"{BT_UART}/power/control", "on")
    # by name: the index can change if the adapter comes back
    for d in sorted(glob.glob("/sys/class/rfkill/rfkill*")):
        if read(f"{d}/name") in names:
            write(f"{d}/soft", "0")
    if BT_POWERED in names:
        try:
            for _ in range(10): # bluetoothd refuses until it has seen the rfkill go
                bt_power(True)
                if bt_powered():
                    break
                time.sleep(0.5)
        except (OSError, subprocess.SubprocessError) as e:
            say(f"bluetooth: {e}")

def wifi_phy():
    phys = sorted(os.listdir("/sys/class/ieee80211")) if os.path.isdir("/sys/class/ieee80211") else []
    return phys[0] if phys else None

def wowlan(on):
    # the Wi-Fi chip keeps its association through the suspend (it renews the keys itself) and wakes the system only
    # when it loses it; off, the kernel disconnects before suspending
    phy = wifi_phy()
    if phy:
        cmd = ["iw", "phy", phy, "wowlan"] + (["enable", "disconnect"] if on else ["disable"])
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)

def nmcli(*args):
    try:
        return subprocess.run(["nmcli"] + list(args), capture_output=True, text=True, timeout=20).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""

def wifi_connected_standby():
    # The Wi-Fi's first stage (user, 2026-12-16): connected, in power save, for cfg["wifi"] seconds, then off.
    # NetworkManager disconnects as logind announces the sleep (PrepareForSleep; measured 2026-12-16, back ~4 s after
    # the wake): asked to wake, it connects again, and the chip keeps the link through the suspends (wowlan).
    # Returns whether the Wi-Fi's radio is on (False: off before the sleep, left alone).
    if nmcli("radio", "wifi") != "enabled":
        return False
    subprocess.run(["busctl", "call", "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
                    "org.freedesktop.NetworkManager", "Sleep", "b", "false"],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=20)
    wowlan(True)
    return True

def radios_note(names):
    # The radios this sleep turned off, on disk: NetworkManager and systemd-rfkill both keep "off" over a reboot, and a
    # sleep can end without a wake (the power-off on a low battery, a forced one, a crash). The next boot then came up
    # without Wi-Fi nor Bluetooth (user, 2026-12-19); quest1-radios.service turns these back on. Empty: all are back.
    try:
        if not names:
            os.unlink(RADIOS)
            return
        with open(RADIOS, "w") as f:
            f.write(" ".join(names) + "\n")
            f.flush()
            os.fsync(f.fileno())
    except OSError:
        pass

def radios_back(limit=90.0):
    # at boot (quest1-radios.service): the radios a sleep turned off and never gave back
    names = read(RADIOS).split()
    if "wifi" in names:
        wifi_on()
    bt = [n for n in names if n != "wifi"]
    # The adapter comes late (quest1-bt), and systemd-rfkill then puts its saved state on it: done once it stayed on 3 s
    end, good = boottime() + limit, 0
    while bt and good < 3 and boottime() < end:
        if os.path.exists(FLAG):
            return 0 # asleep again already: the note is that sleep's now
        soft = [read(f"{d}/soft") for d in glob.glob("/sys/class/rfkill/rfkill*") if read(f"{d}/name") in bt]
        good = good + 1 if soft and all(v == "0" for v in soft) else 0
        if not good:
            bt_restore(bt)
        time.sleep(1.0)
    late = bool(bt) and good < 3
    say(f"radios back on after a sleep that ended without a wake: {' '.join(names)}"
        + (" (no Bluetooth yet: tried again at the next boot)" if late else ""))
    radios_note(bt if late else [])
    return 0

def wifi_off():
    wowlan(False)
    nmcli("radio", "wifi", "off")

def wifi_on():
    nmcli("radio", "wifi", "on")

def app_process(pid):
    # Steam, SteamVR and its dashboard, the desktop in VR, the user's session (PipeWire, portals, Flatpak apps): by
    # systemd cgroup, not by uid. uid 1000 is also Android's "system": Meta's services run as it under libhybris
    # (trackingservice, settingsserver, the modem's helpers...), and so does quest1-powerbutton (2026-12-16: a first
    # version froze them all; nothing broke in a 60 s test, but a frozen modem helper must never happen).
    try:
        with open(f"/proc/{pid}/cgroup") as f:
            path = next((l[3:].strip() for l in f if l.startswith("0::")), "")
    except OSError:
        return False
    if path.rsplit("/", 1)[-1] in KEEP_USER_UNITS:
        return False
    # (the units that delegate their cgroup keep their processes in subgroups: "main", "webui", 2026-12-21)
    return path.startswith("/user.slice/") or any(path == f"/system.slice/{u}" or path.startswith(f"/system.slice/{u}/")
                                                   for u in FREEZE_UNITS)

def freeze_apps():
    # The apps are frozen while asleep, as the kernel's suspend freezes them, the awake standby too (on a PC's USB).
    # The kernel (4.4) has no cgroup v2 freeze: a cgroup v1 freezer hierarchy of its own, which leaves the systemd (v2)
    # cgroups as they are. Returns how many processes.
    g = f"{FREEZER}/standby"
    try:
        os.makedirs(FREEZER, exist_ok=True)
        if not os.path.exists(f"{FREEZER}/cgroup.procs"):
            subprocess.run(["mount", "-t", "cgroup", "-o", "freezer", "q1freeze", FREEZER], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
        os.makedirs(g, exist_ok=True)
    except (OSError, subprocess.SubprocessError) as e:
        say(f"apps not frozen: {e}")
        return 0
    n = 0
    for pid in os.listdir("/proc"):
        if pid.isdigit() and app_process(pid) and write(f"{g}/cgroup.procs", pid):
            n += 1
    return n if write(f"{g}/freezer.state", "FROZEN") else 0

def thaw_user():
    g = f"{FREEZER}/standby"
    write(f"{g}/freezer.state", "THAWED")
    for pid in read(f"{g}/cgroup.procs").split():
        write(f"{FREEZER}/cgroup.procs", pid)

def wake_on_put_on():
    # the "Wake up when the headset is put on" toggle of the Oculus Quest settings page (on when absent)
    import json
    try:
        with open(VRSETTINGS) as f:
            return bool(json.load(f).get("driver_quest1", {}).get("wakeOnPutOn", True))
    except (OSError, ValueError, AttributeError):
        return True

class Prox:
    # The proximity sensor, read like Monado reads it (syncboss_driver_message on /dev/syncboss_powerstate0). An open
    # handle keeps the MCU's proximity wakeup armed (docs/sleep.md); Monado lets go of its own while the headset
    # sleeps. A new handle is told the sensor's state: only a put-on after that wakes (one worn while it was put to
    # sleep wakes once taken off and put back on; the driver holds PROX_ON back until a PROX_OFF in suspend anyway).
    #
    # A put-on while the MCU sleeps (no stream: Meta's stack is stopped) is not told as PROX_ON: the MCU raises its
    # wakeup line and the driver sends SYSTEM_UP alone (the Quest 1 has no wake reasons, "has-wake-reasons: false").
    # Android's stack then streams and gets the state. Here too: on SYSTEM_UP, a stream handle for a moment makes the
    # MCU tell the state (2026-12-16: the first put-on test woke the SoC by syncboss0 and then nothing happened).
    def __init__(self, fd):
        self.fd = fd
        self.stream = None # kept open after a put-on, until Monado has its handle (close())
        self.covered = None
        time.sleep(0.3)
        self.read(ask=False)
        if self.covered is None: # no state told: worn, it would have been
            self.covered = False

    def ask(self):
        # stream for a moment: True when the MCU then tells a put-on
        try:
            stream = os.open(SB_STREAM, os.O_RDONLY | os.O_NONBLOCK)
        except OSError as e:
            say(f"proximity: cannot ask the MCU: {e.strerror}")
            return False
        try:
            end = boottime() + PROX_ASK
            before = self.covered
            while boottime() < end:
                ready, _, _ = select.select([self.fd], [], [], max(0.0, end - boottime()))
                if ready and self.read(ask=False):
                    self.stream, stream = stream, None # streaming, the driver's last state stays PROX_ON
                    return True
                if self.told:
                    break
            state = "covered" if self.told and self.covered else "uncovered" if self.told else "not told"
            say(f"proximity: the MCU woke the system, the sensor is {state}"
                + (" (worn since it was put to sleep)" if before and self.covered else ""))
            return False
        finally:
            if stream is not None:
                os.close(stream)

    def read(self, ask=True):
        # True when the sensor went from uncovered (or unknown) to covered
        put_on = False
        woke = False
        self.told = False
        while True:
            try:
                data = os.read(self.fd, 256)
            except OSError:
                break
            if not data:
                break
            off = 0
            while off + SB_MSG.size <= len(data):
                _, length, _, kind, value = SB_MSG.unpack_from(data, off)
                off += length or SB_MSG.size
                if kind == SB_POWERSTATE and value == SB_SYSTEM_UP:
                    woke = True
                if kind != SB_POWERSTATE or value not in (SB_PROX_ON, SB_PROX_OFF):
                    continue
                covered = value == SB_PROX_ON
                self.told = True
                if covered and self.covered is False:
                    put_on = True
                self.covered = covered
        if woke and ask and not put_on:
            put_on = self.ask()
        return put_on

    def close(self):
        # A new powerstate handle is told the driver's last event. Closed before Monado opened its own (it does when the
        # flag goes), the MCU was reset and went to sleep, and Monado was told SYSTEM_DOWN: it lit the panels only once
        # Meta's stack streamed again, 1.7 s after the put-on (2026-12-16). So both handles stay open until it has its own.
        if self.stream is not None:
            end = boottime() + PROX_HANDOVER
            while boottime() < end and not monado_has_prox():
                time.sleep(0.05)
            os.close(self.stream)
            self.stream = None
        os.close(self.fd)

def monado_has_prox():
    for pid in pids_named("monado-service"):
        try:
            for fd in os.listdir(f"/proc/{pid}/fd"):
                if os.readlink(f"/proc/{pid}/fd/{fd}") == POWERSTATE:
                    return True
        except OSError:
            pass
    return False

def pids_named(name):
    out = []
    for pid in os.listdir("/proc"):
        if pid.isdigit() and read(f"/proc/{pid}/comm") == name:
            out.append(pid)
    return out

def prox_open():
    try:
        return Prox(os.open(POWERSTATE, os.O_RDONLY | os.O_NONBLOCK))
    except OSError as e:
        say(f"no proximity wake: {e.strerror}")
        return None

def wait_wake(fds, t0, prox, timeout):
    # up to timeout seconds (None: forever) for the power button or the headset put on: "button", "prox" or None
    end = None if timeout is None else boottime() + timeout
    while True:
        left = None if end is None else max(0.0, end - boottime())
        ready, _, _ = select.select(fds + ([prox.fd] if prox else []), [], [], left)
        if prox and prox.fd in ready and prox.read():
            return "prox"
        if any(f in ready for f in fds) and power_pressed([f for f in fds if f in ready], t0, 0):
            return "button"
        if not ready or (end is not None and boottime() >= end):
            return None

def alarm_due(alarm):
    return alarm is not None and read_int(f"{RTC}/since_epoch", 0) >= alarm - 1

def run_stack(verb):
    # holo-android-tracking sleep|wake; "sleep" prints "stopped" (it stopped Meta's stack), "idle" (Meta mode, nothing
    # was running) or "none" (Monado reads SyncBoss itself)
    try:
        r = subprocess.run(["/usr/local/sbin/holo-android-tracking", verb], capture_output=True, text=True, timeout=180)
    except (OSError, subprocess.SubprocessError) as e:
        say(f"tracking {verb}: {e}")
        return None
    if r.returncode != 0:
        return None
    words = r.stdout.split()
    return (words[-1] if words else "none") if verb == "sleep" else "ok"

def lock_wait(fds, t0, limit=60.0):
    # the wake worker of the previous sleep may still be starting the stack: wait for it, power button in hand.
    # Returns (lock file, pressed)
    f = open(LOCK, "w")
    end = boottime() + limit
    while True:
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return f, False
        except OSError:
            pass
        if power_pressed(fds, t0, 0.5):
            f.close()
            return None, True
        if boottime() > end:
            say("wake worker still running after 60 s, going on")
            return f, False

def amixer(card, *args):
    return subprocess.run(["amixer", "-q", "-c", card] + list(args), capture_output=True, text=True, timeout=10)

def codec_back(card):
    # the codec's mixer answers once its firmware is reloaded (the driver makes a control wait up to 1 s for it)
    for _ in range(15):
        if amixer(card, "cget", "name=EQ Pre Gain").returncode == 0:
            return True
        time.sleep(1.0)
    return False

def nudge(card, names):
    # The codec's register cache (REGCACHE_RBTREE, cm710x.c) is not marked dirty by its suspend: it still holds the
    # values from before, and a write of an equal value never reaches the chip, which was reset. Write another value
    # first, then the old one back. Also the controls holo-audio start does not set (the volumes).
    for n in names:
        r = subprocess.run(["amixer", "-c", card, "cget", f"name={n}"], capture_output=True, text=True, timeout=10)
        # the "  : values=" line; the "; type=INTEGER,...,values=2,min=..." line before it gives the channel count,
        # which was taken for the value: "Speaker Volume" went from 23,23 (0 dB) to 2,0 at each wake (2026-12-16)
        m = re.search(r"^\s*: values=([0-9,]+)$", r.stdout, re.M)
        if not m:
            continue
        vals = m.group(1)
        other = ",".join("0" if v != "0" else "1" for v in vals.split(","))
        amixer(card, "cset", f"name={n}", other)
        amixer(card, "cset", f"name={n}", vals)

def audio_back():
    cards = read("/proc/asound/cards")
    m = re.search(r"^\s*(\d+) \[.*\]: msm8998-cm710x", cards, re.M)
    if not m:
        say("audio: no sound card")
        return
    card = m.group(1)
    if not codec_back(card):
        say("audio: the codec's mixer does not answer after 15 s")
    names = ["EQ Switch", "Speaker Switch", "Headphone Switch", "Mic Switch", "Headphone Volume", "Speaker Volume",
             "MIC Volume", "EQ Pre Gain"] + [f"EQ Band {i}" for i in range(1, 20)]
    sound_back() # before the switches of the speakers and the headphones are written again
    nudge(card, names)
    r = subprocess.run(["/usr/local/sbin/holo-audio", "start"], capture_output=True, text=True, timeout=60)
    say(f"audio: holo-audio start {'ok' if r.returncode == 0 else 'failed: ' + (r.stdout + r.stderr).strip()[-200:]}")

def audio_worker(audio):
    try:
        # "sound": closed for a suspend that was never tried, the codec was not reset
        if audio == "audio":
            audio_back()
    except (OSError, subprocess.SubprocessError) as e:
        say(f"audio: {e}")
    if audio == "sound" or not sound_open():
        sound_back()

def wake_worker(audio, stack):
    # after resume, detached (systemd-run) so that the panels do not wait for it. Each step on its own: sound failing
    # must never leave Meta's stack stopped (the next sleep would then find nothing to stop and never start it). The
    # sound in a thread beside the stack: one after the other, the tracking came back ~3 s later (2026-12-16).
    with open(LOCK, "w") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        sound = threading.Thread(target=audio_worker, args=(audio,)) if audio else None
        if sound:
            sound.start()
        if stack:
            say(f"tracking: wake {'ok' if run_stack('wake') else 'failed'}")
        if sound:
            sound.join()
    return 0

def spawn_wake(audio, stack):
    cmd = [sys.argv[0] if sys.argv and sys.argv[0] else "/usr/local/sbin/quest1-standby", "--wake"]
    cmd += [audio or "-", "stack" if stack else "-"]
    r = subprocess.run(["systemd-run", "--no-block", "--collect", f"--unit=quest1-sleep-wake-{int(time.time())}"] + cmd,
                       capture_output=True, text=True)
    if r.returncode != 0:
        say(f"cannot start the wake worker: {r.stderr.strip()}")

def report():
    print(f"== {log_path()} (last 20)")
    print("\n".join(read(log_path()).splitlines()[-20:]))
    print("== suspend_stats", suspend_stats())
    print("== wakeup sources that woke the system (wakeup_count > 0)")
    try:
        with open(WAKEUP_SOURCES) as f:
            lines = f.readlines()
        print(lines[0].rstrip())
        for l in lines[1:]:
            c = l.split()
            if len(c) > 3 and c[3] != "0":
                print(l.rstrip())
    except OSError as e:
        print(f"(no {WAKEUP_SOURCES}: {e.strerror}; mount -t debugfs none /sys/kernel/debug)")
    print("== SoC low-power counters the kernel exposes (xo shutdown / vdd min: they must grow over a sleep)")
    found = False
    for pat in ("/sys/kernel/debug/rpm_stats", "/sys/kernel/debug/rpm_master_stats", "/sys/power/rpmh_stats/*",
                "/sys/power/system_sleep/*", "/sys/kernel/debug/qcom_stats/*", "/sys/kernel/debug/*stats*"):
        for p in glob.glob(pat):
            if os.path.isfile(p):
                found = True
                print(f"-- {p}\n{read(p)[:800]}")
    if not found:
        print("(none found)")
    print("== battery", battery())
    return 0

def check_interval(cfg, b, low_start):
    # seconds to the next battery check: often while charging (q1-led shows the charge's colour, repainted at each
    # check), and near the power-off level; None: no check
    if b["charging"]:
        return CHARGING_CHECK
    if cfg["lowbat"] > 0 and (low_start or 0 <= b["cap"] <= cfg["lowbat"] + 3):
        return LOW_CHECK
    if cfg["lowbat"] > 0 and 0 <= b["cap"] <= 15:
        return min(600, cfg["check"] or 600)
    return cfg["check"] or None

def main():
    import signal
    signal.signal(signal.SIGTERM, lambda *a: sys.exit(1)) # finally: below must run, the flag must go
    t0 = boottime()
    m0 = time.monotonic()
    limit = float(os.environ.get("QUEST1_STANDBY_MAX", "0") or 0)
    # Never put tracking to sleep without an open power key to wake it.
    fds = [os.open(p, os.O_RDONLY | os.O_NONBLOCK) for p in devices()]
    if not fds:
        say("no wake button")
        return 1
    cfg = settings()
    b0 = battery()
    # put to sleep at or under the power-off level: not powered off at once (1-2 % or a few minutes later)
    low_start = cfg["lowbat"] > 0 and not b0["charging"] and 0 <= b0["cap"] <= cfg["lowbat"]
    with open(FLAG, "w") as f:
        f.write(f"{int(time.time())}\n")
    say("sleeping until the power button is pressed" + (" (kernel suspend)" if cfg["deep"] else " (awake standby)"))
    elapsed = lambda: boottime() - t0 # the sleep's length, time suspended included
    stack_stopped = suspended = tried = low_battery = frozen = sound_closed = False
    stack_known = True
    can_suspend = False
    by = None
    resumes = {"button": 0, "prox": 0, "rtc": 0, "other": 0}
    other_irqs = {}
    recent = [] # boottimes of the non-button wakeups, for the storm guard
    alarm = None
    lock = None
    bt_was = []
    bt_names = []
    # What kept it awake, for the sleep log: the journal is in RAM, and 11 h at 100 % awake left no trace of their cause
    # once the battery was empty (2026-12-19).
    blockers = {}
    wifi = None # None: untouched, "connected": associated in power save, "off": radio off
    wifi_was_on = False
    prox = None
    next_try = 0.0
    next_check = None
    held_logged = None
    held_tries = 0
    low0 = soc_low()
    try:
        tracking("SIGUSR2")
        # the panels go off and SteamVR settles in its standby first; a press meanwhile wakes at once
        if wait_wake(fds, t0, None, SETTLE):
            by = "button"
        else:
            lock, pressed = lock_wait(fds, t0)
            if pressed:
                by = "button"
        if by is None:
            cfg = settings()
            fan_standby(True)
            how = "kept"
            if cfg["stack"] == "stop":
                # every sleep, the awake standby too: the cameras, the controllers and their tracking stop (#25).
                # SLEEPFILE is written before the stop (holo-android-tracking), so a wake always follows.
                how = run_stack("sleep")
                # None: it failed or took too long, part of it may be stopped. The wake then does both: the stack's (it
                # does nothing when nothing was stopped) and the signal for a stack that was left running
                stack_stopped = how in ("stopped", None)
                stack_known = how is not None
                say(f"tracking stack: {how}")
            can_suspend = cfg["deep"] and how in ("stopped", "idle")
            if cfg["deep"] and not can_suspend:
                # Monado reading SyncBoss itself, or the stop failed: the kernel would restart the SPI stream under
                # it (the head spinning of 2026-11-03). Stay in the awake standby.
                say("not suspending: a SyncBoss client is still open (stack=keep overrides)")
            bt_was = bt_block()
            bt_names = [n for n in bt_was if n not in (BT_UART_AUTO, BT_POWERED)]
            if bt_names:
                radios_note(bt_names)
            wifi_was_on = wifi_connected_standby()
            wifi = "connected" if wifi_was_on else None
            if wake_on_put_on():
                prox = prox_open()
            frozen = freeze_apps()
            leds = {c: read_int(f"/sys/class/leds/{c}/brightness", -1) for c in ("red", "green", "blue")}
            say(f"bluetooth off {len(bt_names)}, wifi {wifi or 'off before'}, proximity wake "
                f"{'on' if prox else 'off'}, {frozen} processes frozen, LED {leds}, battery {b0['cap']} %"
                + (" charging" if b0["charging"] else "") + (" (put to sleep at the power-off level)" if low_start else ""))
            iv = check_interval(cfg, b0, low_start)
            next_check = elapsed() + iv if iv else None
            subprocess.run(["sync"])
        while by is None:
            now = elapsed()
            if limit > 0 and now >= limit:
                say("time limit")
                break
            # the timers, on the sleep's whole length: the Wi-Fi's connected stage, the battery check
            if wifi == "connected" and cfg["wifi"] > 0 and now >= cfg["wifi"]:
                radios_note(bt_names + ["wifi"])
                wifi_off()
                wifi = "off"
                say(f"wifi off after {int(now)} s asleep")
            if next_check is not None and now >= next_check:
                if battery_low(cfg, low_start, now):
                    low_battery = True
                    break
                b = battery()
                if b["charging"]:
                    time.sleep(CHARGING_SHOW) # q1-led paints the charge's colour (it reads every 0.25 s)
                iv = check_interval(cfg, b, low_start)
                next_check = elapsed() + iv if iv else None
            now = elapsed()
            deadlines = [d for d in (cfg["wifi"] if wifi == "connected" and cfg["wifi"] > 0 else None, next_check,
                                     limit if limit > 0 else None) if d is not None]
            to_timer = max(0.0, min(deadlines) - now) if deadlines else None
            if can_suspend and now >= next_try:
                held = held_wakeup_sources()
                # recent storm of wakeups that were not the button: stay out of the suspend loop for a while
                recent = [t for t in recent if boottime() - t < STORM[1]]
                for name in held:
                    blockers[name] = blockers.get(name, 0) + 1
                if held:
                    # a PC on the USB port: the awake standby, until it is unplugged (tried again every RETRY s)
                    if held != held_logged:
                        say(f"awake standby, wakeup sources held: {' '.join(held)}")
                        held_logged = held
                    held_tries += 1
                    usb = any("usb" in name for name in held)
                    next_try = now + (RETRY if usb or held_tries > SOON_TRIES else SOON)
                elif len(recent) >= STORM[0]:
                    say(f"{len(recent)} wakeups in {int(STORM[1])} s, waiting {int(RETRY)} s: {other_irqs}")
                    recent = []
                    next_try = now + RETRY
                else:
                    if held_logged:
                        say("wakeup sources released: suspending")
                    held_logged = None
                    w = wait_wake(fds, t0, prox, 0)
                    if w: # pressed or put on while the stack was being stopped
                        by = w
                        break
                    # each time: the charging sound may have opened it since the last suspend
                    sound_closed = sound_close() or sound_closed
                    alarm = set_alarm(max(1, int(to_timer + 0.999))) if to_timer is not None else None
                    if alarm is None:
                        clear_alarm()
                    # A refusal can come late, with every device suspended already (-EBUSY from the last step, the CPUs): the
                    # codec was reset like in a real sleep, and nobody turned the speakers on again (2026-12-25, no sound).
                    tried = True
                    ok, irq = suspend()
                    if not ok:
                        name = f"refused {irq}"
                        blockers[name] = blockers.get(name, 0) + 1
                        recent.append(boottime())
                        next_try = elapsed() + (SOON if len(recent) < 3 else RETRY)
                        continue
                    suspended = True
                    if alarm_due(alarm):
                        resumes["rtc"] += 1
                        continue # the timers above
                    name = irq_name(irq) if irq not in (None, "?", "") else "?"
                    # the press that woke the kernel (or the proximity's event) is delivered after resume
                    w = wait_wake(fds, t0, prox, PRESS_QUICK if NOT_BUTTON.search(name) else PRESS_WAIT)
                    if w:
                        resumes[w] += 1
                        by = w
                        break
                    resumes["other"] += 1
                    other_irqs[name] = other_irqs.get(name, 0) + 1
                    recent.append(boottime())
                    continue
            # awake: the button, the proximity sensor, the next timer, the next try at suspending
            waits = [w for w in (to_timer, max(0.0, next_try - elapsed()) if can_suspend else None) if w is not None]
            w = wait_wake(fds, t0, prox, min(waits) if waits else None)
            if w:
                by = w
        if by:
            say("power button, waking up" if by == "button" else "headset put on, waking up")
    finally:
        wall = elapsed()
        awake = time.monotonic() - m0
        b1 = battery()
        # The apps and the panels first: Monado lights the panels as the flag goes, and opens its own proximity handle
        # again (so closing ours after does not reset the MCU). Before, the radios, the fan and the wake worker came
        # first, and the panels lit 0.6 s after the put-on was seen (2026-12-16).
        try:
            if frozen:
                thaw_user()
        finally:
            # the press that woke the kernel must not count as a press for Steam: written before the flag goes
            try:
                with open(FLAG + "-wake", "w") as f:
                    f.write(str(time.monotonic()))
            finally:
                os.unlink(FLAG)
        if not low_battery:
            if suspended or tried or sound_closed or stack_stopped:
                spawn_wake("audio" if suspended or tried else "sound" if sound_closed else None, stack_stopped)
            if not (stack_stopped and stack_known):
                tracking("SIGUSR1") # the stack was left running: it only needs RUNNING back
        if prox:
            prox.close()
        fan_standby(False)
        clear_alarm()
        if not low_battery:
            bt_restore(bt_was)
            if wifi == "off" and wifi_was_on:
                wifi_on()
            if bt_names or wifi:
                radios_note([])
            if wifi:
                wowlan(False)
        if lock:
            lock.close()
        d = b1["uah"] - b0["uah"] if b0["uah"] >= 0 and b1["uah"] >= 0 else None
        record(f"slept {int(wall)} s, CPUs awake {int(awake)} s ({awake * 100 / max(wall, 0.001):.1f} %), "
               f"resumes button {resumes['button']} prox {resumes['prox']} rtc {resumes['rtc']} other "
               f"{resumes['other']} {other_irqs or ''}, "
               + (f"kept awake by {dict(sorted(blockers.items(), key=lambda kv: -kv[1])[:6])}, " if blockers else "")
               + ("no suspend possible, " if not can_suspend and wall > 60 else "")
               + f"battery {b0['cap']} -> {b1['cap']} %"
               + (f", charge {d / 1000:+.1f} mAh = {d / 1000 / (wall / 3600):+.1f} mA mean" if d is not None and wall > 60
                  else "")
               + (", charging" if b1["charging"] else "") + (", stack stopped" if stack_stopped else "")
               + (f", SoC at its lowest {(soc_low() - low0) / 1000:.0f} s" if suspended else "")
               + (f", wifi {wifi}" if wifi else "") + (", POWER OFF (battery)" if low_battery else "")
               + f", deep={cfg['deep']}")
    return 0

if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--report":
        sys.exit(report())
    if len(sys.argv) > 1 and sys.argv[1] in ("--enable", "--disable"):
        # the kernel suspend (the default) or the awake standby only; the next sleep reads it
        with open(SETTING, "w") as f:
            f.write("" if sys.argv[1] == "--enable" else "awake\n")
        sys.exit(0)
    if len(sys.argv) > 3 and sys.argv[1] == "--wake":
        sys.exit(wake_worker(sys.argv[2] if sys.argv[2] in ("audio", "sound") else None, sys.argv[3] == "stack"))
    if len(sys.argv) > 1 and sys.argv[1] == "--sound-back": # q1-chargesound, while asleep
        sys.exit(0 if sound_back() else 1)
    if len(sys.argv) > 1 and sys.argv[1] == "--radios-back":
        sys.exit(radios_back())
    sys.exit(main())
EOF
chmod 755 /usr/local/sbin/quest1-standby

cat > /etc/systemd/system/quest1-radios.service <<'EOF'
[Unit]
Description=Wi-Fi and Bluetooth back on after a sleep that ended without a wake
ConditionPathExists=/var/lib/quest1-sleep-radios
After=NetworkManager.service

[Service]
ExecStart=/usr/local/sbin/quest1-standby --radios-back

[Install]
WantedBy=multi-user.target
EOF

mkdir -p /etc/systemd/system/systemd-suspend.service.d
cat > /etc/systemd/system/systemd-suspend.service.d/quest1-standby.conf <<'EOF'
# Frame mode: "Sleep" runs quest1-standby (a kernel suspend, or the awake standby while a PC holds the USB port)
[Service]
ExecStart=
ExecStart=/usr/local/sbin/quest1-standby
TimeoutStartSec=infinity
# a killed standby must not leave the flag behind: every power press would then count as the wake press
ExecStopPost=/bin/rm -f /run/quest1-standby
# ... nor leave the user's apps frozen (quest1-standby's freezer)
ExecStopPost=-/bin/sh -c 'echo THAWED > /run/q1freeze/standby/freezer.state'
# ... nor the sound card shut to PipeWire (sound_close)
ExecStopPost=-/bin/chmod 0660 /dev/snd/pcmC0D0p /dev/snd/pcmC0D0c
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
# Also Steam's own "sleep when idle" setting, counted from when the headset was taken off (AutoSleep below).
import os, re, select, struct, subprocess, sys, time

KEY_POWER, EV_KEY = 116, 1
EVENT = struct.Struct("llHHi")
STANDBY = "/run/quest1-standby"
LONG = 1.0
UNWORN = "/tmp/quest1-unworn" # Monado keeps it while nobody wears the headset (1.5 s after the sensor is uncovered)
STEAM_CONFIG = "/home/steamos/.local/share/Steam/config/config.vdf"
PSY = "/sys/class/power_supply"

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

def woke_at():
    # quest1-standby writes its monotonic time there as it lets go of the press that woke the kernel (the flag may be
    # gone before this loop sees that press)
    try:
        with open(STANDBY + "-wake") as f:
            return float(f.read())
    except (OSError, ValueError):
        return -1e9

def steam(url):
    print(f"quest1-powerbutton: {url}", flush=True)
    # (holo-steam-session.sh's command, not /usr/bin/steam: an installed headset has none, and every press ended this service,
    # 2026-12-23)
    try:
        subprocess.Popen(["/usr/local/bin/steam", url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError as e:
        print(f"quest1-powerbutton: {e}", flush=True)

def power_menu():
    # Steam draws its power menu in the dashboard and does not open that: over a game with the dashboard closed nothing
    # showed (worn, 2026-12-28). vrdash wakes the dashboard's pages as well, and they stay awake while it is open.
    try:
        subprocess.run(["/usr/local/bin/vrdash", "steam"], timeout=5, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       env=dict(os.environ, XDG_RUNTIME_DIR="/run/user/1000", LD_LIBRARY_PATH="/opt/steamvr/bin/linuxarm64"))
    except (OSError, subprocess.TimeoutExpired) as e:
        print(f"quest1-powerbutton: {e}", flush=True)
    steam("steam://longpowerpress")

def idle_settings():
    # Steam's "sleep after" setting, on battery and on the charger (config.vdf, "system" section; seconds, 0 = never;
    # absent: never)
    try:
        with open(STEAM_CONFIG, errors="replace") as f:
            text = f.read()
    except OSError:
        return 0, 0
    def get(key):
        m = re.search(r'"%s"\s+"(\d+)"' % key, text)
        return int(m.group(1)) if m else 0
    return get("IdleSuspendBatterySeconds"), get("IdleSuspendACSeconds")

def on_charger():
    for n in ("usb", "dc"):
        try:
            with open(f"{PSY}/{n}/online") as f:
                if f.read().strip() == "1":
                    return True
        except OSError:
            pass
    return False

class AutoSleep:
    """Steam's automatic sleep: once the headset has been off the head for Steam's "sleep after" time (on battery or
    on the charger), the same steam://shortpowerpress as the button. Steam's own timer never fires here: it counts
    the idle time of its logind session, and Steam runs as a system service, in none (2026-12-16; it never slept). The
    time counts from the latest of the removal and the last wake, so a headset woken by the button and left off goes
    back to sleep after the full time again; one request per removal and wake."""

    def __init__(self):
        self.since = None # monotonic time the headset was found off the head
        self.sent = False
        self.sent_at = 0.0

    def tick(self, now, unworn_age, limit, asleep, woke):
        # unworn_age: seconds since Monado made UNWORN (None: worn); limit: Steam's setting (0: never)
        if unworn_age is None:
            self.since, self.sent = None, False
            return False
        if self.since is None:
            self.since = now - max(0.0, unworn_age)
        start = max(self.since, woke)
        if self.sent and woke > self.sent_at:
            self.sent = False
        if asleep or self.sent or limit <= 0 or now - start < limit:
            return False
        self.sent, self.sent_at = True, now
        return True

def unworn_age():
    try:
        return max(0.0, time.time() - os.stat(UNWORN).st_mtime)
    except OSError:
        return None

def main():
    fds = [os.open(p, os.O_RDONLY | os.O_NONBLOCK) for p in devices()]
    if not fds:
        print("quest1-powerbutton: no qpnp_pon input device", flush=True)
        return 1
    down = None        # monotonic time of the current press, None when released
    skip = False       # the current press woke the headset, or already sent its long press
    standby_seen = 0.0 # last time the standby flag was seen
    auto = AutoSleep()
    next_auto = 0.0
    while True:
        now = time.monotonic()
        if os.path.exists(STANDBY):
            standby_seen = now
        if now >= next_auto:
            next_auto = now + 2.0
            battery, charger = idle_settings()
            if auto.tick(now, unworn_age(), charger if on_charger() else battery, now - standby_seen < 2.5,
                         max(woke_at(), standby_seen)):
                print("quest1-powerbutton: off the head for Steam's sleep time", flush=True)
                steam("steam://shortpowerpress")
        if down is not None and not skip and now - down >= LONG:
            power_menu()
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
                    skip = os.path.exists(STANDBY) or now - standby_seen < 1.0 or now - woke_at() < 1.0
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
