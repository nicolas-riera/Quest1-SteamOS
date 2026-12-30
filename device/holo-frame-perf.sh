#!/bin/sh
# The Steam Frame's performance features in Steam's quick menu (Performance tab), docs/frame-features.md.
# Run as root: sh holo-frame-perf.sh install   (uninstall removes it)
#  - q1-steamos-manager.service: the com.steampowered.SteamOSManager1 D-Bus API Steam looks for ("SteamOSManager:
#    daemon not present" in its log otherwise): Manual GPU Clock (KGSL devfreq) and the performance profiles
#    (CPU/GPU ceilings). device/q1-steamos-manager.py; runs as steamos on Steam's session bus.
#  - q1-perfhud.service: the Performance Overlay Level (Steam writes <Steam>/config/mangohud.conf for mangoapp, which
#    needs gamescope: absent here) as a head-locked SteamVR overlay. src/q1perfhud, built by tools/build-native.sh
#    (/usr/local/bin/q1-perfhud), shows the picture of the Frame's own mangoapp (/usr/lib/quest1/mangoapp, fetched by the
#    installer), or its own numbers without it. Steam writes that file only when told mangoapp is there: steam.service's drop-in.
#  - The Performance tab itself: src/gamescopeid preloaded into Steam (IN_GAMESCOPE), and q1-steamui-patch.service,
#    which keeps the web UI off the per-game VR overlay browsers IN_GAMESCOPE also turns on, and sends the VR
#    keyboard's keys in Steam's own pages through SteamVR rather than XTest (device/q1-steamui-patch.py).
set -e
case "$1" in
install) ;;
uninstall)
	systemctl disable --now q1-steamos-manager.service q1-perfhud.service q1-steamui-patch.service 2>/dev/null || true
	systemctl disable --now quest1-steam-page.path 2>/dev/null || true
	rm -f /etc/systemd/system/quest1-steam-page.path /etc/systemd/system/quest1-steam-page.service /usr/local/sbin/quest1-steam-page
	rm -f /etc/systemd/system/q1-steamos-manager.service /etc/systemd/system/q1-perfhud.service \
		/etc/systemd/system/q1-steamui-patch.service /usr/local/sbin/q1-steamui-patch \
		/etc/systemd/system/steam.service.d/q1-perfhud.conf /etc/systemd/system/quest1-steamvr.service.wants/q1-perfhud.service \
		/usr/local/sbin/q1-mangoapp-sys /usr/local/sbin/q1-steamos-manager /usr/local/sbin/q1-steamos-manager-perms /usr/local/lib/libquest1_gamescopeid.so \
		/usr/share/dbus-1/system.d/com.steampowered.SteamOSManager1.conf
	systemctl daemon-reload
	exit 0 ;;
*) echo "usage: $0 install|uninstall" >&2; exit 2 ;;
esac

install -m 755 "$(dirname "$0")/q1-steamos-manager.py" /usr/local/sbin/q1-steamos-manager

# The files the daemon writes go to steamos (sysfs keeps a chown until the device goes away): the daemon then needs no
# root and no polkit. Android's power HAL, masked from them (holo-android-tracking.sh), is the only other writer.
cat > /usr/local/sbin/q1-steamos-manager-perms <<'EOF'
#!/bin/sh
# q1-steamos-manager-perms: hand the clock knobs q1-steamos-manager writes to steamos (ExecStartPre=+ of its unit).
for f in /sys/class/kgsl/kgsl-3d0/devfreq/min_freq /sys/class/kgsl/kgsl-3d0/devfreq/max_freq \
	/sys/devices/system/cpu/cpu[0-9]*/cpufreq/scaling_max_freq; do
	[ -e "$f" ] && chown steamos "$f"
done
exit 0
EOF
chmod 755 /usr/local/sbin/q1-steamos-manager-perms

cat > /etc/systemd/system/q1-steamos-manager.service <<'EOF'
[Unit]
Description=SteamOS Manager API for Steam's quick menu (GPU clock, performance profile), q1-steamos-manager
After=user@1000.service
Wants=user@1000.service
# Steam looks for the name at start (and watches for it later): before it when both start together
Before=steam.service

[Service]
Type=notify
NotifyAccess=main
User=steamos
# Steam's own bus (steam.service sets the same): the daemon claims com.steampowered.SteamOSManager1 on it
Environment=DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus XDG_RUNTIME_DIR=/run/user/1000
ExecStartPre=+/usr/local/sbin/q1-steamos-manager-perms
ExecStart=/usr/bin/python3 -u /usr/local/sbin/q1-steamos-manager
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

# QUEST1_SM_BUS=system (in a drop-in) claims the name on the system bus instead: this lets steamos own it there
cat > /usr/share/dbus-1/system.d/com.steampowered.SteamOSManager1.conf <<'EOF'
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <policy user="steamos">
    <allow own="com.steampowered.SteamOSManager1"/>
  </policy>
  <policy context="default">
    <allow send_destination="com.steampowered.SteamOSManager1"/>
  </policy>
</busconfig>
EOF

# Performance overlay: Steam writes mangohud.conf only when its environment says mangoapp is there. With presets
# supported the file holds "preset=<level>" (0 to 4). STEAM_DISABLE_MANGOAPP_ATOM_WORKAROUND: no xprop calls on
# gamescope's overlay window (Steam's DISPLAY is our Xvfb).
mkdir -p /etc/systemd/system/steam.service.d
cat > /etc/systemd/system/steam.service.d/q1-perfhud.conf <<'EOF'
# Steam connects to SteamOSManager (session bus, object manager at /) once at its start: the daemon goes first
[Unit]
Wants=q1-steamos-manager.service q1-steamui-patch.service
After=q1-steamos-manager.service

[Service]
Environment=STEAM_USE_MANGOAPP=1 STEAM_MANGOAPP_PRESETS_SUPPORTED=1 STEAM_DISABLE_MANGOAPP_ATOM_WORKAROUND=1
# The Performance tab of the quick menu, in VR, needs the web UI's IN_GAMESCOPE (steamui.so's one Plat_IsGamescope call
# for it); src/gamescopeid answers yes to that call site only (steam-q1 keeps an LD_PRELOAD from the environment).
# q1-steamui-patch.service keeps the per-game VR overlay browsers IN_GAMESCOPE would also open away: closing a game
# crashed steamwebhelper, then vrcompositor, through them (docs/frame-features.md, 2026-12-03).
Environment=LD_PRELOAD=/usr/local/lib/libquest1_gamescopeid.so
EOF

install -m 755 "$(dirname "$0")/q1-steamui-patch.py" /usr/local/sbin/q1-steamui-patch
cat > /etc/systemd/system/q1-steamui-patch.service <<'EOF'
[Unit]
Description=Undo IN_GAMESCOPE's side effects in Steam's web UI: per-game VR overlay browsers, VR keyboard (CDP)
# with Steam: started before it (the remote debugging flag file is read at Steam's start), stopped with it
Before=steam.service
PartOf=steam.service

[Service]
User=steamos
# Steam's CEF opens its remote debugging port (127.0.0.1:8080 only) when this file exists in its root
ExecStartPre=/bin/sh -c 'mkdir -p /home/steamos/.local/share/Steam && touch /home/steamos/.local/share/Steam/.cef-enable-remote-debugging'
ExecStart=/usr/bin/python3 -u /usr/local/sbin/q1-steamui-patch
# what it asks of quest1-steam-page.path; gone with it, and so with each restart of Steam
RuntimeDirectory=q1-steamui-patch
Restart=always
RestartSec=5
Nice=5
EOF

# Steam without its page in VR (class VrPage in q1-steamui-patch.py, issue #291) is started again: twice an hour at most, and never
# before somebody has signed in, where it shows other pages
cat > /usr/local/sbin/quest1-steam-page <<'EOF'
#!/bin/sh
rm -f /run/q1-steamui-patch/no-vr-page
[ ! -e /etc/steamos-oobe-image ] && grep -qs '"AccountName"' /home/steamos/.local/share/Steam/config/loginusers.vdf || exit 0
T=${TIMES:-/run/quest1-steam-page}
read -r now rest < /proc/uptime
now=${now%.*}
before=$(tail -n 2 "$T" 2>/dev/null | head -n 1)
if [ "$(tail -n 2 "$T" 2>/dev/null | wc -l)" = 2 ] && [ $((now - before)) -lt 3600 ]; then
	echo "Steam lacks its page in VR, and was started again twice in the last hour: left as it is"
	exit 0
fi
echo "$now" >> "$T"
echo "Steam lacks its page in VR: started again"
exec systemctl restart steam.service
EOF
chmod 755 /usr/local/sbin/quest1-steam-page
cat > /etc/systemd/system/quest1-steam-page.path <<'EOF'
[Unit]
Description=Steam lacks its page in VR

[Path]
PathExists=/run/q1-steamui-patch/no-vr-page

[Install]
WantedBy=multi-user.target
EOF
cat > /etc/systemd/system/quest1-steam-page.service <<'EOF'
[Unit]
Description=Steam started again, for its page in VR
# the limit is the script's: systemd's would end the .path unit too, until a restart
StartLimitIntervalSec=0

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/quest1-steam-page
EOF

# mangoapp reads the chip from the kernel's files, as an AMD one (src/q1perfhud/mangoapp.h): q1-perfhud writes these, and its unit
# shows them to both in the place of the real ones. The rest of /sys/class is there as it is: the graphics driver needs its part.
cat > /usr/local/sbin/q1-mangoapp-sys <<'EOF'
#!/bin/sh
# (/proc/1/root: the real ones, also from where the unit shows these)
D=${1:-/run/q1-mangoapp} SYS=${SYS:-/proc/1/root/sys/class}
C=$D/class G=$D/pci/0000:00:00.0
rm -rf "$D"
[ -x "${APP:-/usr/lib/quest1/mangoapp/mangoapp}" ] || exit 0
mkdir -p $C $G/hwmon/hwmon0 $D/drivers/amdgpu $D/bus/pci
cp -a $SYS/. $C/ 2>/dev/null
rm -rf $C/drm $C/hwmon $C/powercap $C/thermal $C/power_supply
mkdir -p $C/drm/renderD128 $C/hwmon $C/thermal/thermal_zone0 $C/power_supply
cp -a $SYS/power_supply/battery $C/power_supply/ 2>/dev/null
ln -s $D/drivers/amdgpu $G/driver
ln -s $D/bus/pci $G/subsystem
ln -s $G $C/drm/renderD128/device
ln -s $G $D/gpu
ln -s $C/thermal/thermal_zone0/temp $D/cpu_temp
echo cpu0-thermal > $C/thermal/thermal_zone0/type
echo 0x1002 > $G/vendor
echo 0x0001 > $G/device
grep -s MemTotal /proc/meminfo | while read -r _ kb _; do echo $((kb * 1024)); done > $G/mem_info_vram_total
W="$G/gpu_busy_percent $G/mem_info_vram_used $G/hwmon/hwmon0/temp1_input $G/hwmon/hwmon0/freq1_input $C/thermal/thermal_zone0/temp"
for f in $W; do echo 0 > "$f"; done
: > $D/mangohud.conf
[ "$(id -u)" != 0 ] || chown steamos $W $D/mangohud.conf
exit 0
EOF
chmod 755 /usr/local/sbin/q1-mangoapp-sys

cat > /etc/systemd/system/q1-perfhud.service <<'EOF'
[Unit]
Description=Performance overlay (Steam's Performance Overlay Level) as a head-locked SteamVR overlay
After=quest1-steamvr.service quest1-vrsession.service
BindsTo=quest1-steamvr.service

[Service]
User=steamos
Environment=XDG_RUNTIME_DIR=/run/user/1000 HOME=/home/steamos
# its picture goes through the graphics driver, loaded once the overlay is shown (src/q1desktop/q1gfx.h)
Environment=LD_PRELOAD=/opt/hybris/lib/libbionictls.so
Environment=LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/opt/hybris/lib QUEST1_STEAMVR_COMPAT=1
ExecStartPre=+/usr/local/sbin/q1-mangoapp-sys
BindPaths=-/run/q1-mangoapp/class:/sys/class -/run/q1-mangoapp/pci:/sys/bus/pci/devices
ExecStart=/usr/local/bin/q1-perfhud
Restart=always
RestartSec=5
Nice=5
MemoryLow=16M
EOF

systemctl daemon-reload
systemctl enable q1-steamos-manager.service quest1-steam-page.path
systemctl add-wants quest1-steamvr.service q1-perfhud.service
