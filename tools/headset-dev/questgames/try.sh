#!/bin/bash
# try.sh: does a Quest game's engine run here at all? (issue #168, docs/quest-games.md). As steamos, SteamVR running.
#
#   try.sh get                    download the engine and three free apps, each checked against its hash
#   try.sh check                  what the engine finds here: CPU, seccomp, OpenXR (no game, no panels needed)
#   OURS=FOLDER try.sh gles       does the headset's own OpenGL ES driver carry a game, step by step (docs/quest-games.md)
#   try.sh run APP [SECONDS]      APP: hello-gl, hello-vk (Khronos' hello_xr: OpenXR), quake (QuakeQuest: VrApi)
#   OURS=FOLDER try.sh dump APP [SECONDS]   the same, and some of its pictures as files, read at each place they pass on their
#                                 way to SteamVR; ends with the path of an archive of them and the logs
#   OURS=FOLDER try.sh trace APP  what holds its frames: two seconds of its calls, submissions and waits, and vrcompositor's (needs the
#                                 Vulkan layer built with ../app-trace.patch; frames.py beside this script)
#   try.sh clean                  delete all of it
#   OURS=FOLDER try.sh ...        the same with our own engine (src/questgames): FOLDER holds encore-engine
#
# The engine is Venture's own arm64 release (GPL-3.0-or-later), unchanged. The apps are given away by their authors on
# their own release pages and ask Meta nothing: hello_xr (Apache-2.0), QuakeQuest (GPL-2.0, with the shareware episode).
# No account: the engine is told "local", and its platform calls then have nobody to ask for.
set -euo pipefail
D=${Q1_TRY_DIR:-$HOME/.local/share/quest-games-try}
E=$D/engine/Venture-linux-arm64 RUN=venture-runtime
if [ -n "${OURS:-}" ]; then # beside the release's Java half, ANGLE and FFmpeg, where it looks for them
	RUN=encore-engine
	mkdir -p "$E"
	install -m 755 "$OURS/encore-engine" "$E/encore-engine"
fi
GH=https://github.com
FILES="
engine.tar.gz 4f956ca160a177ef8f100cf72c16f12187ccb09becdcb5867c0883b7c66df332 $GH/Villagers654/Venture/releases/download/v0.3.2.1/Venture-0.3.2.1-linux-aarch64.tar.gz
hello-gl.apk 29ae01ef6a4fea41d67816f7051698f2694ab08ced4c16c02bdd978e62975962 $GH/KhronosGroup/OpenXR-SDK-Source/releases/download/release-1.1.65/hello_xr-OpenGLES-release-1.1.65.apk
hello-vk.apk 80eaa7105fdefda2936fc74622ac91fec7cf60a9940090b6bb58d92e0a73c2ab $GH/KhronosGroup/OpenXR-SDK-Source/releases/download/release-1.1.65/hello_xr-Vulkan-release-1.1.65.apk
quake.apk 7dd912f1b5b37b30cc831379355c2858b6c16b3dc7f41d70d146c0b696269d70 $GH/Team-Beef-Studios/QuakeQuest/releases/download/v1.4.1/quakequest-1.4.1.apk"

get() {
	mkdir -p "$D/engine" "$D/dl"
	while read -r name sum url; do
		[ -n "$name" ] || continue
		if ! echo "$sum  $D/dl/$name" | sha256sum -c --status 2>/dev/null; then
			echo "get: $name"
			curl -fSL --progress-bar -o "$D/dl/$name.part" "$url"
			echo "$sum  $D/dl/$name.part" | sha256sum -c --quiet
			mv "$D/dl/$name.part" "$D/dl/$name"
		fi
	done <<<"$FILES"
	[ -x "$E/venture-runtime" ] || tar -xzf "$D/dl/engine.tar.gz" -C "$D/engine"
	app hello-gl org.khronos.openxr.hello_xr.opengles 1.1.65 1065
	app hello-vk org.khronos.openxr.hello_xr.vulkan 1.1.65 1065
	app quake com.drbeef.quakequest 1.4.1 10
	du -sh "$D"
}

# What the engine reads of an installed app: the file Venture's own import writes (common/meta/store.cpp, Plan::json). "import"
# means that it does not come from Meta's store and has no number there; without a number, any other source is refused
# ("Platform launch plan does not match the APK", ovrplatform/provider.cpp:600).
app() { # name package version versionCode
	mkdir -p "$D/apps/$1"
	ln -f "$D/dl/$1.apk" "$D/apps/$1/$2.apk"
	printf '{"appId":"","binaryId":"","package":"%s","version":"%s","versionCode":%d,"source":"import","installedAddons":[],"files":[{"id":"","name":"%s.apk","size":%d,"kind":"apk","required":true,"asset_type":"","metadata":"","language":null,"iap_item":null}]}\n' \
		"$2" "$3" "$4" "$2" "$(stat -c %s "$D/dl/$1.apk")" >"$D/apps/$1/plan.json"
}

# the environment of SteamVR's own clients here (device/holo-desktop.sh, q1apps), SteamVR as the OpenXR runtime, and the
# two extensions that today's ANGLE wants and the Adreno 540's driver lacks (quest1_vkshim.c)
environment() {
	export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)} DISPLAY=${DISPLAY:-:1}
	export DBUS_SESSION_BUS_ADDRESS=${DBUS_SESSION_BUS_ADDRESS:-unix:path=$XDG_RUNTIME_DIR/bus}
	export LD_PRELOAD=/opt/hybris/lib/libbionictls.so
	export LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/opt/hybris/lib:/opt/steamvr/bin/linuxarm64
	export QUEST1_STEAMVR_COMPAT=1 QUEST1_VKSHIM_EMULATE=1
	export XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json
	export VENTURE_DATA_DIR=$D/data VENTURE_HEADSET=quest VENTURE_MIRROR=off VENTURE_PASSTHROUGH=0 VENTURE_LOG_LEVEL=${LEVEL:-1}
	export ENCORE_REPORT_SECONDS=${ENCORE_REPORT_SECONDS:-10} # where the time of a frame goes, that often
	export VENTURE_RESOLUTION=1216x1344 VENTURE_FRAME_RATE=72 # what the headset tells its games (src/questgames, cli.cpp)
}

run() { # name seconds
	local log=$D/logs/$1.log t=${2:-40} pid avail low=999999 code=0 cpu=0 now
	mkdir -p "$D/logs" "$D/data"
	rm -f "$log"
	pgrep -x vrserver >/dev/null || { echo "run: SteamVR does not run" >&2; exit 2; }
	(environment; exec timeout -k 5 $((t + 60)) "$E/$RUN" --game "$D/apps/$1" --account local --log "$log" \
		--run-seconds "$t") >"$D/logs/$1.out" 2>&1 &
	pid=$!
	# the headset locks up when memory runs out (AGENTS.md, section 2): the game goes first
	while kill -0 $pid 2>/dev/null; do
		avail=$(awk '/MemAvailable/{print int($2 / 1024)}' /proc/meminfo)
		[ "$avail" -lt "$low" ] && low=$avail
		now=$(awk '{print ($14 + $15) / 100}' "/proc/$(pgrep -nx "$RUN")/stat" 2>/dev/null) && cpu=$now
		if [ "$avail" -lt 220 ]; then
			echo "run: $avail MB left, stopped" >&2
			pkill -9 -x "$RUN" || true
		fi
		sleep 0.5
	done
	wait $pid || code=$?
	echo "exit $code, lowest available $low MB, $cpu s of CPU; $log, $D/logs/$1.out"
	[ -z "${VENTURE_XR_DUMP_DIR:-}" ] || return 0
	grep -E "^ E \[runtime\]|^ *[0-9.]+ +[0-9]+ (E|W) |into SteamVR|frame-path|\[hot\]|timeline|blob cache|black one behind|drawn at its geometry|Own driver|Foveation|Frames submitted|Multiview|\[facts\]|engine |Host |ANGLE|Vulkan|first frame|Exit code" "$log" | cut -c1-300 | head -80
}

# Where a black picture was still one: "Look" (src/questgames, native_gles_look.cpp) and the engine's own files of what SteamVR was handed.
dump() { # name seconds
	local to=$D/dump/$1
	rm -rf "$to" "$to.tar.gz"
	mkdir -p "$to"
	VENTURE_XR_DUMP_DIR=$to VENTURE_XR_DUMP_EVERY=600 run "$1" "${2:-45}" || true
	cp "$D/logs/$1.log" "$D/logs/$1.out" "$to/" 2>/dev/null || true
	grep -E " E | W \[gles\]|Look|into SteamVR|black one behind|drawn at its geometry|Layer |layers arrangement|Eye routing|Presentation formats|Frames submitted|frame-path|\[hot\]|timeline|blob cache" \
		"$D/logs/$1.log" | grep -v "resolves to null" | cut -c1-600 | head -90
	echo "--- the last frame written:"
	tail -1 "$to/layers.jsonl" 2>/dev/null | cut -c1-900
	tar -C "$D/dump" -czf "$to.tar.gz" "$1"
	rm -rf "$to"
	ls -la "$to.tar.gz"
}

trace() { # name
	local to=$D/trace/$1
	rm -rf "$to" "$to.tar.gz" /tmp/quest1-apptrace-*.txt 2>/dev/null || true
	mkdir -p "$to"
	(sleep "${TRACE_AT:-25}"; touch /tmp/quest1-apptrace) &
	ENCORE_TRACE=1 run "$1" 35 | grep -E "^exit|Frames submitted|frame-path|timeline" | cut -c1-500 || true
	wait $! || true
	cp /tmp/quest1-apptrace-*.txt "$D/logs/$1.log" "$to/"
	python3 "$(dirname "$0")/frames.py" "$to"/quest1-apptrace-*.txt >"$to/frames.txt" || true
	tar -C "$D/trace" -czf "$to.tar.gz" "$1"
	grep -v "^ *[0-9.]* .*quest1" "$to/frames.txt" | cut -c1-200 | head -"${LINES_SHOWN:-150}"
	rm -f /tmp/quest1-apptrace /tmp/quest1-apptrace-*.txt
	ls -la "$to.tar.gz"
}

# Every check in one process, a line at a time. If a driver ends it (134, 139), the ways to share after that one are tried in others, and
# the first again with glibc's own checks of the heap at each step, which say where it was spoilt.
gles() {
	local out=$D/logs/gles.out way=0 code=0 first=
	mkdir -p "$D/data" "$D/logs"
	while [ "$way" -lt 7 ]; do
		code=0
		(environment; export ENCORE_GLES=native ENCORE_GLES_WAY=$way; exec timeout 60 "$E/$RUN" --gles-check) >"$out" 2>&1 || code=$?
		grep -v "I \[gles\] Own driver" "$out" | cut -c1-300
		echo "exit $code"
		[ "$code" -ge 124 ] || break
		first=${first:-$way}
		way=$(($(sed -n 's/^ *way \([0-9]\):.*/\1/p' "$out" | tail -1 | grep . || echo 6) + 1))
	done
	[ -n "$first" ] || return 0
	echo "--- with glibc's checks of the heap"
	(environment; export ENCORE_GLES=native ENCORE_GLES_WAY=$first MALLOC_CHECK_=3 LD_PRELOAD="$LD_PRELOAD /usr/lib/libc_malloc_debug.so"
		exec timeout 60 "$E/$RUN" --gles-check) 2>&1 | grep -v "I \[gles\] Own driver" | cut -c1-300 || true
}

case "${1:-}" in
get) get ;;
check) (environment; mkdir -p "$D/data"; timeout 60 "$E/$RUN" --host-check) ;;
gles) gles ;;
run) run "${2:?hello-gl, hello-vk or quake}" "${3:-40}" ;;
dump) dump "${2:?hello-gl, hello-vk or quake}" "${3:-45}" ;;
trace) trace "${2:?hello-gl, hello-vk or quake}" ;;
clean) rm -rf "$D" ;;
*) sed -n '2,18s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
