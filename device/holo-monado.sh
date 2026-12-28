#!/bin/sh
# Install the Quest 1 Monado build (headset tree /root/monado/build, else the prebuilt one already in
# /opt/monado: tools/build-native.sh, unpacked by the installer) as the system OpenXR runtime, started at boot. The MDP compositor target keeps the panels off and the GPU at its normal
# governor whenever no app is showing frames.
set -e
B=/root/monado/build
P=/opt/monado

if [ -d $B ]; then
	install -Dm755 $B/src/xrt/targets/service/monado-service $P/bin/monado-service
	install -Dm755 $B/src/xrt/targets/cli/monado-cli $P/bin/monado-cli
	install -Dm755 $B/src/xrt/targets/openxr/libopenxr_monado.so $P/lib/libopenxr_monado.so
fi
[ -x $P/bin/monado-service ] || { echo "no Monado build in $B or $P" >&2; exit 1; }
mkdir -p /etc/xdg/openxr/1
ln -sf $P/share/openxr/1/openxr_monado.json /etc/xdg/openxr/1/active_runtime.json

# binder nodes 0666 as on Android: non-root Vulkan/gralloc clients (SteamVR as steamos) need them
echo 'KERNEL=="binder|hwbinder|vndbinder", MODE="0666"' > /etc/udev/rules.d/60-quest1-binder.rules

cat > /etc/systemd/system/monado.service <<'EOF'
[Unit]
Description=Monado OpenXR runtime (Quest 1 native: SyncBoss IMU, MDP panels)
Requires=android-gralloc.service android-configstore.service
After=android-gralloc.service android-configstore.service
# Ordering only (Meta's stack is not required: Monado also runs on SyncBoss alone). systemd stops units in the reverse
# of this order, so at a shutdown Monado goes first and the panels go black from it, as on the Steam Frame. Without it
# the whole stack stopped at once and the panels went dark blue as soon as shutdown was chosen (tracking gone,
# 2026-12-20, the user comparing with a Frame's shutdown). Boot is unchanged: android-tracking-boot starts this stack
# in one blocking transaction ordered before Monado already.
After=android-sensors-hal.service android-trackingservice.service android-q1trackd.service
# never given up: without it the panels stay black until a reboot (systemd's default: five starts in 10 s)
StartLimitIntervalSec=0

[Service]
# the IPC socket must be connectable by steamos (SteamVR's driver_quest1 is an OpenXR client)
UMask=0000
# libhybris needs bionic's TLS layout; the IPC socket goes to $XDG_RUNTIME_DIR
Environment=LD_PRELOAD=/opt/hybris/lib/libbionictls.so
Environment=XDG_RUNTIME_DIR=/run/monado HOME=/root
# graphics path (layers rendered at 85 %, then mesh distortion): 5.7 ms GPU for a quad layer vs
# 17.7 ms with the compute path, which misses every vsync on the Adreno 540
Environment=XRT_NO_STDIN=1 XRT_COMPOSITOR_SCALE_PERCENTAGE=85 XRT_COMPOSITOR_COMPUTE=0
# The Adreno driver draws straight to memory, as for vrcompositor, whose file this is (holo-frame-mode.sh): the re-projection is one pass over
# each panel, which tiles only make longer. 2.27 -> 1.72 ms of each of the panels' frames in a game (2026-12-28, docs/direct-scanout.md)
BindReadOnlyPaths=-/etc/quest1/qgl_config-steamvr.txt:/data/vendor/gpu/qgl_config.txt
RuntimeDirectory=monado
RuntimeDirectoryMode=0755
ExecStart=/opt/monado/bin/monado-service
# The target blanks the panels itself; make sure they end up off whatever happens.
ExecStopPost=/bin/sh -c 'echo msm-adreno-tz > /sys/class/kgsl/kgsl-3d0/devfreq/governor; echo 4 > /sys/class/graphics/fb0/blank'
# and the big cores' lowest clock it raises while the panels show something (comp_window_mdp_panels.c, set_cpu_floor)
ExecStopPost=-/bin/sh -c 'for c in 4 5 6 7; do d=/sys/devices/system/cpu/cpu$c/cpufreq; [ -w $d/scaling_min_freq ] && cat $d/cpuinfo_min_freq > $d/scaling_min_freq && break; done'
Restart=on-failure
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF

# OpenXR apps: same socket directory, the hybris Vulkan, bionic TLS
cat > /usr/local/bin/xr-run <<'EOF'
#!/bin/sh
# xr-run <command...>: run an OpenXR app against the native Quest Monado service
export XDG_RUNTIME_DIR=/run/monado LD_LIBRARY_PATH=/opt/hybris/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export LD_PRELOAD=/opt/hybris/lib/libbionictls.so${LD_PRELOAD:+:$LD_PRELOAD}
exec "$@"
EOF
chmod 755 /usr/local/bin/xr-run

systemctl daemon-reload
systemctl enable monado.service
