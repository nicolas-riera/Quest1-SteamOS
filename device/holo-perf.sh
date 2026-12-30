#!/bin/sh
# Keep the Quest 1 responsive under memory pressure (run as root on the native Holo system).
# The 3.8 GB RAM is shared by the CPU and the GPU; Steam + SteamVR + the dashboard's CEF
# processes push it into swap. The 4 GB swap file on userdata thrashes so hard that the whole
# system stalls (load 20+, sshd no longer answers). So:
#   - zram (compressed RAM swap, zstd) with a higher priority than the swap file;
#   - sshd protected from the OOM killer and scheduled ahead of the desktop/VR processes.
set -e

cat > /usr/local/sbin/quest1-zram <<'EOF'
#!/bin/sh
# quest1-zram start|stop: 3 GB zram swap (zstd), used before the swap file. SteamVR + Steam fill 1.5 GB
# (2026-11-02: full, then the slow swap file on the loop device, and vrcompositor's pages swapped out).
# zstd: 256 MB of the headset's swapped pages (zero pages left out) took 60 MB against 94 MB with lz4
# (2026-11-05), for 19 us per 4 KiB page read back instead of 7 (the swap file: milliseconds) and
# compression ~3x slower, paid by kswapd during bursts only (~1 page/s swapped at rest)
Z=/sys/block/zram0
case "$1" in
start)
	grep -q /dev/zram0 /proc/swaps && exit 0
	echo 1 > $Z/reset 2>/dev/null || true
	echo zstd > $Z/comp_algorithm 2>/dev/null || echo lz4 > $Z/comp_algorithm
	echo 4 > $Z/max_comp_streams 2>/dev/null || true
	echo 3072M > $Z/disksize
	mkswap /dev/zram0 >/dev/null
	swapon -p 100 /dev/zram0
	;;
stop)
	swapoff /dev/zram0 2>/dev/null || true
	echo 1 > $Z/reset
	;;
esac
EOF
chmod 755 /usr/local/sbin/quest1-zram

cat > /etc/systemd/system/quest1-zram.service <<'EOF'
[Unit]
Description=Quest 1 compressed RAM swap (zram, zstd)
DefaultDependencies=no
Before=swap.target
After=systemd-modules-load.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/quest1-zram start
ExecStop=/usr/local/sbin/quest1-zram stop

[Install]
WantedBy=swap.target
EOF

# Memory runs short (Steam's webhelpers, SteamVR): compress idle anonymous memory into zram rather
# than drop the file cache, which comes back from the loop-mounted image (I/O wait, kswapd at 50 %,
# Steam's audio crackling until it settles; 2026-11-03). The file swap has the lower priority, it
# only takes what zram can't. min_free_kbytes: room for allocations without direct reclaim stalls.
cat > /etc/sysctl.d/90-quest1-vm.conf <<'EOF'
# 160: idle memory into zram (110 us a page out, 20 back) before the programs' code, which is read again from storage. Needs
# kernel/swappiness-cgroup2.patch; until 2026-12-22 this said 100 and Steam, SteamVR and the apps ran with 60 all the same.
vm.swappiness=160
vm.page-cluster=0
vm.min_free_kbytes=49152
# 2026-12-12: kswapd starts ~96 MB earlier and keeps ~160 MB free. With Chromium's five YouTube tabs, a stream and
# Steam's dashboard, free memory sat at the low watermark (63-90 MB) for minutes, then a burst of GPU allocations (not
# swappable) sent everything, SteamVR's real-time threads included, into direct reclaim within 2 s: the moment the
# headset froze (the freeze itself was the loop device's worker reclaiming into holo.img's own journal, fixed in the
# kernel: kernel/loop-worker-noio.patch). Reclaim done ahead by kswapd keeps real-time threads out of it. MemAvailable
# reads ~96 MB lower for it (the watermarks are subtracted), which q1-memguard's thresholds were checked against.
vm.extra_free_kbytes=98304
# Android's values on this headset (init rc): write dirty pages back early and in small amounts, so that a burst of
# writes (Steam's caches, the journal) never queues hundreds of MB in front of the page reads everything waits for
vm.dirty_background_ratio=5
vm.dirty_expire_centisecs=200
# a CPU that goes idle takes a waiting thread from another from 50 us of expected idleness on, not 500: with a page open over
# the stream's or the dashboard's real-time threads, Chromium's compositor waited 13 % of the time for a CPU, 17 % before
kernel.sched_migration_cost_ns=50000
EOF

# Steam Link VR (vrlink) receives the PC's video over UDP and asks for a socket buffer larger than the kernel's
# default cap (208 KiB, "could not set socket buffer size"): with it, ~500 datagrams/s were dropped on the headset
# itself (/proc/net/snmp RcvbufErrors), which vrlink took as network loss (FEC retries, decoder resets; 2026-11-11).
# Only a cap: memory goes to the sockets that ask.
cat > /etc/sysctl.d/90-quest1-net.conf <<'EOF'
net.core.rmem_max=16777216
EOF

# Block devices as Android tunes them: CFQ without idling (slice_idle/group_idle 0: idling is for spinning disks, on
# flash it holds reads back), 128 KiB read-ahead (512 by default: under memory pressure every code page fault read
# 512 KiB). On 2026-11-08 the headset froze twice under memory pressure with Steam busy: every process that needed a
# page from the disk (code, the ext4 journal) waited for minutes (q1-hangwatch), SSH included.
cat > /usr/local/sbin/quest1-io <<'EOF'
#!/bin/sh
for q in /sys/block/sd[a-z]/queue /sys/block/loop[0-9]*/queue; do
	[ -d "$q" ] || continue
	echo 128 > "$q/read_ahead_kb" 2>/dev/null
	[ -e "$q/iosched/slice_idle" ] && echo 0 > "$q/iosched/slice_idle"
	[ -e "$q/iosched/group_idle" ] && echo 0 > "$q/iosched/group_idle"
done
exit 0
EOF
chmod 755 /usr/local/sbin/quest1-io
cat > /etc/systemd/system/quest1-io.service <<'EOF'
[Unit]
Description=Quest 1 block device tuning (Android's values)
DefaultDependencies=no
After=local-fs.target

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/quest1-io

[Install]
WantedBy=sysinit.target
EOF

# Steam's and SteamVR's largest files read at the boot, ahead of their start (2026-12-21). Mapped and read page by page,
# with the small read-ahead above, SteamVR's web UI waited ~2 s for the flash as it started and Steam's about as much; in
# one go the flash gives 480-680 MB/s, so all of it (780 MB) takes 2-4 s of background reading. The dashboard came at
# 28.1-29.4 s instead of 33.4. The loop device reads holo.img directly, so nothing is cached twice, and the page cache
# gives the memory back. By name, so that an update of Steam changes nothing; a file that is gone is skipped.
cat > /usr/local/sbin/quest1-prefetch <<'EOF'
#!/bin/sh
S=/home/steamos/.local/share/Steam
V=/opt/steamvr/bin
WEB="libcef.so resources.pak icudtl.dat libGLESv2.so"
cd $S/steamrtarm64 2>/dev/null && cat steam steamclient.so steamui.so steamwebhelper $WEB friendsui.so steamservice.so \
	../linuxarm64/steamclient.so 2>/dev/null
find $S/steamui -maxdepth 2 \( -name '*.js' -o -name '*.css' \) -size +512k -exec cat {} + 2>/dev/null
cd $V/linuxarm64 2>/dev/null && cat vrserver vrcompositor vrclient.so 2>/dev/null
cd $V/vrwebhelper/linuxarm64 2>/dev/null && cat vrwebhelper $WEB 2>/dev/null
exit 0
EOF
chmod 755 /usr/local/sbin/quest1-prefetch
cat > /etc/systemd/system/quest1-prefetch.service <<'EOF'
[Unit]
Description=Steam's and SteamVR's largest files read ahead of their start
DefaultDependencies=no
# (not before the modem's daemons: from the first mounts on, it held them and all that waits for them back by 0.3 s)
After=local-fs.target android-modem-rpc.service

[Service]
Type=exec
ExecStart=/usr/local/sbin/quest1-prefetch
StandardOutput=null
Nice=19

[Install]
WantedBy=multi-user.target
EOF

# CPU frequencies: the kernel starts with the performance governor (CONFIG_CPU_FREQ_DEFAULT_GOV_PERFORMANCE) and
# Android's init switches to interactive; nothing did here, so all 8 cores ran at their top clock all the time
# (1.9 and 2.3 GHz): the SoC sat at 75-85 C and the fan jumped to full (2026-11-11). Interactive with the values of
# Qualcomm's msm8998 init script: each cluster at its "hispeed" clock as soon as it is 90 % busy, higher when the load
# stays.
cat > /usr/local/sbin/quest1-cpufreq <<'EOF'
#!/bin/sh
tune() { # cpu hispeed_freq target_loads
	P=/sys/devices/system/cpu/$1/cpufreq
	[ -d $P ] || return 0
	echo interactive > $P/scaling_governor || return 0
	I=$P/interactive
	echo 1 > $I/use_sched_load; echo 1 > $I/use_migration_notif; echo 1 > $I/ignore_hispeed_on_notif
	echo 19000 > $I/above_hispeed_delay; echo 90 > $I/go_hispeed_load; echo 20000 > $I/timer_rate
	echo 1 > $I/io_is_busy; echo 19000 > $I/min_sample_time; echo 79000 > $I/max_freq_hysteresis
	echo $2 > $I/hispeed_freq; echo "$3" > $I/target_loads
}
tune cpu0 1248000 "80 1747200:95"
tune cpu4 1574400 "80 1958400:90 2112000:95"
exit 0
EOF
chmod 755 /usr/local/sbin/quest1-cpufreq
cat > /etc/systemd/system/quest1-cpufreq.service <<'EOF'
[Unit]
Description=Quest 1 CPU frequency governor (Android's interactive values)
DefaultDependencies=no
After=systemd-modules-load.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/quest1-cpufreq

[Install]
WantedBy=sysinit.target
EOF

# Reclaim the Steam client's memory before SteamVR's, Monado's, the passthrough's and the tracking's (cgroup v2
# memory.low). On this 4.4 kernel a cgroup is only protected while all its ancestors are below their own memory.low
# too (mem_cgroup_low()), so system.slice gets one larger than the RAM: until 2026-11-08 it had none and these
# protections did nothing. steam.service has none: it is what goes to swap first.
mkdir -p /etc/systemd/system/system.slice.d
printf '[Slice]\nMemoryLow=8G\n' >/etc/systemd/system/system.slice.d/quest1-memory.conf
for u in quest1-steamvr:700M quest1-frame-dashboard:400M monado:150M android-trackingservice:150M \
	android-sensors-hal:64M android-q1trackd:32M android-ovrstub:16M q1-ptprovider:64M q1-perfhud:16M \
	systemd-journald:16M; do
	mkdir -p /etc/systemd/system/${u%%:*}.service.d
	printf '[Service]\nMemoryLow=%s\n' "${u#*:}" >/etc/systemd/system/${u%%:*}.service.d/quest1-memory.conf
done
# The sound too (2026-12-22): PipeWire and its Pulse server, 15 MB together, read 100000 pages back from zram over an
# evening with little memory. They run in the user's session, so every cgroup above them needs its value as well (the
# others in there have none and are not protected). And the journal above: Monado's and SteamVR's threads wait for it
# when it does not read what they log.
for d in user.slice user-.slice; do
	mkdir -p /etc/systemd/system/$d.d
	printf '[Slice]\nMemoryLow=8G\n' >/etc/systemd/system/$d.d/quest1-memory.conf
done
mkdir -p /etc/systemd/system/user@.service.d /etc/systemd/user/session.slice.d
printf '[Service]\nMemoryLow=8G\n' >/etc/systemd/system/user@.service.d/quest1-memory.conf
printf '[Slice]\nMemoryLow=8G\n' >/etc/systemd/user/session.slice.d/quest1-memory.conf
for u in pipewire pipewire-pulse wireplumber; do
	mkdir -p /etc/systemd/user/$u.service.d
	printf '[Service]\nMemoryLow=24M\n' >/etc/systemd/user/$u.service.d/quest1-memory.conf
done

# The apps (Flatpak apps such as Chromium, in the user's app.slice) share a budget: over MemoryHigh their own pages
# are reclaimed first (to zram), over MemoryMax the kernel ends one of their processes (Chromium's renderers have the
# highest oom_score_adj: a tab), so one app can't take the memory the headset itself runs on (2026-12-12). A YouTube
# video in Chromium charges ~520 MB.
mkdir -p /etc/systemd/user/app.slice.d
printf '[Slice]\nMemoryHigh=768M\nMemoryMax=1G\n' >/etc/systemd/user/app.slice.d/50-quest1-memory.conf

mkdir -p /etc/systemd/system/sshd.service.d
cat > /etc/systemd/system/sshd.service.d/quest1-priority.conf <<'EOF'
# stay reachable when the headset is overloaded (inherited by the sessions)
[Service]
OOMScoreAdjust=-900
Nice=-10
EOF

# q1-hangwatch: what blocks the headset (D-state threads with their kernel stacks, spinning real-time threads), into
# the kernel log that pstore keeps across a reboot (src/hangwatch, built by tools/build-native.sh)
cat > /etc/systemd/system/q1-hangwatch.service <<'EOF'
[Unit]
Description=Log hung and spinning threads to the kernel log (pstore)
ConditionFileIsExecutable=/usr/local/sbin/q1-hangwatch
# early: udev's helpers hung for 3 min at some boots (2026-11-08)
DefaultDependencies=no
Conflicts=shutdown.target
Before=shutdown.target

[Service]
ExecStart=/usr/local/sbin/q1-hangwatch
Restart=always
RestartSec=5

[Install]
WantedBy=sysinit.target
EOF

# q1-memguard (src/memguard, built by tools/build-native.sh; MGSRC=<src/memguard copy> builds it here): when memory
# runs out, it ends the biggest app (a Chromium tab, a game) before the headset freezes. Linux 4.4 has no PSI, the
# kernel's OOM killer acts long after the headset stopped answering, and there is no lmkd: on 2026-12-01 a stream with
# the dashboard and Chromium open froze everything (storage thrash), and only the power button helped.
if [ -n "$MGSRC" ]; then
	gcc -std=gnu11 -O2 -Wall -Wextra -o /usr/local/sbin/q1-memguard.new "$MGSRC/q1_memguard.c"
	mv /usr/local/sbin/q1-memguard.new /usr/local/sbin/q1-memguard
fi
cat > /etc/systemd/system/q1-memguard.service <<'EOF2'
[Unit]
Description=End the biggest app when memory runs out, before the headset freezes (q1-memguard)
DefaultDependencies=no
Conflicts=shutdown.target
Before=shutdown.target

[Service]
ExecStart=/usr/local/sbin/q1-memguard
OOMScoreAdjust=-1000
LimitMEMLOCK=infinity
Restart=always
RestartSec=2

[Install]
WantedBy=sysinit.target
EOF2
# quest1-gameswap on|off: a Quest game that needs nearly all the memory there is, run by q1-memguard while less than 300 MB are available and once no
# game runs (src/memguard/q1_webtrim.h, WEBTRIM_SHORT; docs/performance.md, 2026-12-27). Pistol Whip runs beside Steam with these three together:
# - what is coldest goes to storage, 1 GB before anything goes to zram: that holds its pages in the memory itself, 780 MB of it. The file is made for
#   the game and gone after it. Pages come back 8 at a time, zram's one by one as always (SWP_FAST);
# - the reserve that is kept free (vm.extra_free_kbytes, above) goes from 160 to 70 MB;
# - a page of a program that is read back brings 3 others along, not 31: at 128 KiB each time 45 MB a second were read, and as much was thrown out for it.
cat > /usr/local/sbin/quest1-gameswap <<'EOF2'
#!/bin/sh
F=${Q1_GAMESWAP_FILE:-/var/swap/games} S=${Q1_GAMESWAP_STATE:-/run/quest1-gameswap} P=${Q1_GAMESWAP_PROC:-/proc} B=${Q1_GAMESWAP_BLOCK:-/sys/block}
keep() { # FILE VALUE: written, what was there kept once
	[ -e "$1" ] || return 0
	grep -qs "^$1 " "$S" || echo "$1 $(cat "$1")" >> "$S"
	echo "$2" > "$1"
}
case ${1:-} in
on)
	touch "$S"
	keep $P/sys/vm/extra_free_kbytes 8192
	keep $P/sys/vm/page-cluster 3
	for q in $B/sd[a-z]/queue/read_ahead_kb; do keep "$q" 16; done
	grep -q "^$F " $P/swaps && exit 0
	rm -f "$F" # (left by a headset that was switched off meanwhile)
	# (500 MB stay free at least: the game writes its saves there)
	mkdir -p "${F%/*}" && [ "$(df -Pk "${F%/*}" | awk 'NR == 2 { print $4 }')" -ge 1536000 ] && fallocate -l 1000M "$F" && chmod 600 "$F" && mkswap "$F" > /dev/null && swapon -p 200 "$F" || rm -f "$F"
	;;
off)
	while read -r f v; do echo "$v" > "$f"; done < "$S"
	# what is still there is read back: not in a hurry, Steam's menu is being used. Without the room for it: again a little later (q1-memguard)
	if grep -q "^$F " $P/swaps; then ionice -c 3 nice -n 10 swapoff "$F" || { sleep 5; exit 1; }; fi
	rm -f "$F" "$S"
	;;
*) echo "usage: quest1-gameswap on|off" >&2; exit 2 ;;
esac
EOF2
chmod 755 /usr/local/sbin/quest1-gameswap
# A headset that goes off or starts again in such a game leaves the file. Nothing took it away until the next game that needs one: 1 GB of the user's
# storage, for good for who plays no other
mkdir -p /etc/tmpfiles.d
echo 'r! /var/swap/games' > /etc/tmpfiles.d/quest1-gameswap.conf

[ -x /usr/local/sbin/q1-memguard ] && systemctl enable q1-memguard.service ||
	echo "holo-perf: /usr/local/sbin/q1-memguard missing (tools/build-native.sh, or MGSRC=)" >&2

# Core dumps. Holo's pattern hands them to systemd-coredump with %d and %F (a pidfd), which this 4.4 kernel does not
# know, and PID 1 never accepts a connection on /run/systemd/coredump here either ("Failed to send coredump datagram:
# Connection refused", the socket's NAccepted 0): every crash was lost, those at a Steam Link VR stream's end on
# 2026-11-17 included. q1-core writes them itself, compressed, one at a time (another crash meanwhile is only logged),
# the last 4 kept (256 MB in all), none when less than 1.5 GB would stay free or with `quest1-log off`. They hold the process's memory (tokens, connection IDs):
# read them on the headset (gdb), never copy them into the repository.
cat > /usr/local/sbin/q1-core <<'EOF'
#!/bin/sh
# q1-core PID SIGNAL TIME COMM: the core on stdin (kernel.core_pattern)
umask 077
D=${CORES:-/var/lib/q1-cores}
mkdir -p -m 700 $D
log() { echo "q1-core: $4 (pid $1) signal $2: $5" > "$KMSG"; }
# `quest1-log off` (device/q1-log.py): no core written, it is the process's memory, and no line
off=
if awk -F= '{ sub(/\r$/, ""); gsub(/^[ \t]+|[ \t]+$/, "", $1) } $1 == "log" && NF > 1 { split($2, w, " "); off = w[1] == "off" }
	END { exit !off }' "${CONF:-/etc/quest1/log.conf}" 2>/dev/null; then
	off=1 KMSG=/dev/null
fi
KMSG=${KMSG:-/dev/kmsg}
# Steam's shared memory broken: Steam's web UI and vrserver then die of SIGBUS (7) as they start, again and again, until
# Steam itself starts anew (2026-12-22: 11 times, no dashboard, SteamVR down; a crash of one of its clients had left it so).
# Three of Steam's or SteamVR's processes within 60 s: Steam is restarted, once in 3 minutes at most.
steam_bus() { # PID SIGNAL RUNDIR
	[ "$2" = 7 ] || return 0
	case "$(readlink "${PROC:-/proc}/$1/exe")" in */Steam/* | /opt/steamvr/*) ;; *) return 0 ;; esac
	now=$(date +%s)
	echo "$now" >> "$3/q1-steam-bus"
	[ "$(awk -v n="$now" 'n - $1 < 60' "$3/q1-steam-bus" | wc -l)" -ge 3 ] || return 0
	[ $((now - $(cat "$3/q1-steam-bus.last" 2>/dev/null || echo 0))) -ge 180 ] || return 0
	echo "$now" > "$3/q1-steam-bus.last"
	rm -f "$3/q1-steam-bus"
	echo "q1-core: Steam's shared memory is broken: Steam restarted" > "$KMSG"
	systemctl --no-block restart steam.service
}
steam_bus "$1" "$2" "${RUNDIR:-/run}" 2>/dev/null
[ -z "$off" ] || exit 0
exec 9> $D/.lock
if ! flock -n 9; then
	log "$@" "dropped (another dump is being written)"; exit 0
fi
if [ "$(df -Pk $D | awk 'NR == 2 { print $4 }')" -lt 1572864 ]; then
	log "$@" "dropped (low disk space)"; exit 0
fi
ls -1t $D/core.* 2>/dev/null | tail -n +4 | xargs -r rm -f
F=$D/core.$4.$1.$3.zst
head -c 4294967296 | nice -n 10 zstd -q -1 -o "$F" && log "$@" "$F" || { rm -f "$F"; log "$@" "write failed"; }
# 256 MB for all of them together, the newest first (the four of one day held 42 MB, 2026-12-23)
total=0
for f in $(ls -1t $D/core.* 2>/dev/null); do
	size=$(stat -c %s "$f")
	if [ $((total + size)) -le ${CORES_MAX:-268435456} ]; then total=$((total + size)); else rm -f "$f"; fi
done
exit 0
EOF
chmod 755 /usr/local/sbin/q1-core
echo 'kernel.core_pattern=|/usr/local/sbin/q1-core %P %s %t %e' > /etc/sysctl.d/90-quest1-core.conf

# Steam's own minidumps (breakpad): one for each of its asserts the first time it is hit, at every Steam start, and
# one per crash of Steam, SteamVR or their helpers, in /tmp/dumps. /tmp is in memory and they are never sent (the
# upload fails here): 68 asserts and 4 crashes, 57 MB, after 3.5 hours with Steam restarted often (2026-12-12). The
# asserts go after 30 minutes; a crash's dump stays a day (vrcompositor's are sometimes the only record of a crash:
# Steam's handler takes the signal before the kernel's core). Read them on the headset only.
# SteamVR's logs are in memory too (/tmp/steamvr/logs, quest1-frame-settings): one over 8 MB is emptied. Its writer goes on
# at its old place or at the end, either way without the memory of what was before.
cat > /etc/systemd/system/q1-dumps-trim.service <<'EOF'
[Unit]
Description=Drop Steam's old minidumps and SteamVR's biggest logs from /tmp (memory)

[Service]
Type=oneshot
ExecStart=-/usr/bin/find /tmp/dumps -maxdepth 1 -type f ( -name assert_*.dmp -mmin +30 -o -name crash_*.dmp -mmin +1440 ) -delete
ExecStart=-/usr/bin/find /tmp/steamvr/logs -maxdepth 1 -type f -size +8M -exec truncate -s 0 {} +
EOF
cat > /etc/systemd/system/q1-dumps-trim.timer <<'EOF'
[Unit]
Description=Drop Steam's old minidumps from /tmp every 15 minutes

[Timer]
OnBootSec=15min
OnUnitActiveSec=15min

[Install]
WantedBy=timers.target
EOF

# the storage's free blocks (q1-trim.sh says when and why); it looks every 10 minutes whether nobody wears the headset
install -m 755 "$(dirname "$0")/q1-trim.sh" /usr/local/sbin/q1-trim.new && mv /usr/local/sbin/q1-trim.new /usr/local/sbin/q1-trim
cat > /etc/systemd/system/q1-trim.service <<'EOF'
[Unit]
Description=Tell the storage its free blocks, every 3 days while nobody wears the headset

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/q1-trim
Nice=19
IOSchedulingClass=idle
EOF
cat > /etc/systemd/system/q1-trim.timer <<'EOF'
[Unit]
Description=Look whether the storage's free blocks can be told now

[Timer]
OnBootSec=10min
OnUnitActiveSec=10min

[Install]
WantedBy=timers.target
EOF

# TZ set for every service. With TZ unset, glibc's localtime() frees and strdup()s its copy of the zone name and stats
# /etc/localtime at every call (tzset_internal); with TZ set and unchanged it returns at once. That malloc is what
# turned a vrcompositor crash into a hang (2026-12-12, 18:07): glibc found the heap corrupted and aborted with an arena
# lock held, Steam's crash handler (crashhandler.so) called localtime() in the signal handler and waited on that lock
# forever, and every thread that stamps a log line then waited on tzset_lock, the render loop with them. Without the
# malloc, the handler gets to the end, the process dies and SteamVR starts again. The cost: a time zone changed while
# running applies to a service after its restart. Chromium's ICU reads this value as a zone's name, so the steam-q1 and
# steamvr-q1 launchers give the zone by its name instead: with the path, Steam's pages crashed on a date (2026-12-26).
install -d /etc/systemd/system.conf.d
printf '[Manager]\nDefaultEnvironment=TZ=:/etc/localtime\n' > /etc/systemd/system.conf.d/quest1-tz.conf

systemctl daemon-reload
systemctl enable quest1-zram.service q1-hangwatch.service quest1-io.service quest1-cpufreq.service \
	quest1-prefetch.service q1-dumps-trim.timer q1-trim.timer
systemctl start quest1-zram.service q1-hangwatch.service q1-dumps-trim.timer q1-trim.timer
systemctl restart quest1-io.service quest1-cpufreq.service
[ -x /usr/local/sbin/q1-memguard ] && systemctl restart q1-memguard.service
sysctl -q --system || true
echo "holo-perf: zram swap on, sshd protected (restart sshd to apply: systemctl restart sshd)"

# ssh sessions: pam_systemd creates a logind session + scope per connection and the scope is never
# reaped here ("abandoned"), so every ssh command leaked a session (400+ after an hour of agent polling)
# and slowed logind/systemd. sshd gets the system-login session stack without pam_systemd.
[ -f /etc/pam.d/sshd.orig ] || cp /etc/pam.d/sshd /etc/pam.d/sshd.orig
cat > /etc/pam.d/sshd <<'PAM'
#%PAM-1.0
auth      include   system-remote-login
account   include   system-remote-login
password  include   system-remote-login
session   optional  pam_loginuid.so
session   optional  pam_keyinit.so       force revoke
session   include   system-auth
session   optional  pam_lastlog2.so      silent
session   optional  pam_motd.so
session   optional  pam_mail.so          dir=/var/spool/mail standard quiet
session   optional  pam_umask.so
session   required  pam_env.so
PAM
