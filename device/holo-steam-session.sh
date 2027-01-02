#!/bin/sh
# Steam session on the native Quest 1: the arm64 Steam client (Big Picture) on a virtual X server,
# shown in the headset by xscreen (an OpenXR quad layer on Monado).
#   xvfb.service      Xvfb :1, 1280x720 (the Frame's gamescope screen), framebuffer exported as an XWD file in /run/xvfb
#   steam.service     steam-q1 -gamepadui -steamos3 -steamdeck -steamframe -skipinitialbootstrap (Frame identity: ON_FRAME, Frame OOBE; docs/frame-mode.md) as steamos (restarts itself after client self-updates)
#   steam-screen.service  shows the Steam screen in VR (xscreen); the Monado target keeps the
#                     panels off while the proximity sensor says the headset is not worn
# The webhelper's GPU process (Chromium) renders on the Adreno: ANGLE Vulkan through libhybris, with
# X11 presentation by quest1_vkshim (docs/steam-gpu.md). QUEST1_STEAM_GPU=0 and
# QUEST1_FREEDRENO=0 in steam.service's environment go back to Mesa llvmpipe.
# Remote Play encodes on the headset's venus encoder: /dev/video-enc0 (the Frame's node name) and
# libquest1_v4l2.so preloaded into the client, which turns Steam's mainline V4L2 calls into what the
# downstream msm_vidc driver takes (src/v4l2shim, docs/streaming.md). The same library has the decoder
# (q1-hwdec <program> preloads it).
# Usage (on the headset): [VKSRC=<src/vklayer-steamvr copy>] [V4L2SRC=<src/v4l2shim copy>] [RPSRC=<src/rpspectator copy>]
#   [MTSRC=<src/memtrim copy>] [SCSRC=<src/q1screencast copy>] holo-steam-session.sh install
#   VKSRC: build and install the Vulkan shim + dlopen redirect into /usr/local/lib/quest1-vk-steam
#   V4L2SRC: build and install /usr/local/lib/libquest1_v4l2.so (the image has it from tools/build-native.sh;
#            the copy needs src/vklayer-steamvr/quest1_views.h and src/steamvr-quest1/quest1_hmd_pose.h next to it,
#            as in the repo)
#   RPSRC: build and install /usr/local/lib/libquest1_rpspectator.so (src/rpspectator; same)
#   MTSRC: build and install /usr/local/lib/libquest1_memtrim.so (src/memtrim; same)
#   SCSRC: build and install /usr/local/bin/q1screencast (src/q1screencast; same)
set -e

# --- Steam launcher -------------------------------------------------------------------------------
cat > /usr/local/bin/steam-q1 <<'EOF'
#!/bin/bash
# Launch the arm64 Steam client the way the Frame RUNSTEAM.sh does (links + env), with our args.
# The time zone by its name. Every service has TZ=:/etc/localtime (holo-perf.sh), and Chromium's ICU takes what follows the colon for
# the zone's name: "Etc/Unknown" in Steam's pages, and those that show a date in it crashed ("RangeError: Invalid time zone
# specified", an update's notes, 2026-12-26). TZ stays set: without it a crash could hang (holo-perf.sh)
z=$(readlink /etc/localtime)
case "$z" in */zoneinfo/?*) export TZ=":${z#*/zoneinfo/}" ;; esac
S=$HOME/.local/share/Steam
mkdir -p ~/.steam
ln -sTfn $S ~/.steam/steam; ln -sTfn $S ~/.steam/root
ln -sTfn $S/linux32 ~/.steam/sdk32; ln -sTfn $S/linux64 ~/.steam/sdk64
ln -sTfn $S/linuxarm64 ~/.steam/sdkarm64; ln -sTfn $S/steamrtarm64 ~/.steam/binarm64
ln -sTfn $S/ubuntu12_32 ~/.steam/bin32; ln -sTfn $S/ubuntu12_64 ~/.steam/bin64
export LD_LIBRARY_PATH=$S/steamrtarm64 STEAM_RUNTIME=$S/ubuntu12_32/steam-runtime
# Steam plays its startup movie at every start: unseen in Xvfb, but heard. Empty overrides in
# config/uioverrides (not one of Steam's verified files) fail to play, which Steam takes as the movie's end.
mkdir -p $S/config/uioverrides/movies
for m in $S/steamui/movies/*startup*.webm; do
	o=$S/config/uioverrides/movies/${m##*/}
	[ -e "$m" ] && [ ! -e "$o" ] && : > "$o"
done
# webhelper GPU process on the Adreno (ANGLE Vulkan via libhybris, docs/steam-gpu.md);
# QUEST1_STEAM_GPU=0 goes back to Mesa llvmpipe. Steam's xcomposite workaround re-composites
# every CEF window with GLX on llvmpipe (~2 cores while the UI animates): off by default here,
# QUEST1_STEAM_CEF_ARGS= (empty) keeps it.
if [ "${QUEST1_STEAM_GPU:-1}" = 1 ]; then
	export STEAM_CEF_GPU_CMD_PREFIX=steam-webhelper-gpu
	set -- -cef-disable-gpu-sandbox ${QUEST1_STEAM_CEF_ARGS--cef-disable-xcomposite-workaround} "$@"
fi
# Every window at a scale of 1, not 1.5: the dashboard's page is 1280x720, 1.4 texels for a pixel of the panels, and costs the GPU half. Steam's
# own option, so that the web pages in that window (the store, a sign-in) have its scale too (docs/performance.md, 2026-12-26). Only with a
# SteamVR that holo-steamvr.sh told of it: the bar and the menus would be a third smaller.
grep -qsF '/*quest1 scale 1*/' /opt/steamvr/resources/webinterface/dashboard/*.js && set -- "$@" -disablehighdpi
# Steam's VR UI: the webhelper browser process hands it to SteamVR (vrclient: OPAQUE_FD textures
# and timeline semaphores shared with vrcompositor), so its Vulkan must be the Adreno's: libhybris
# TLS, quest1_vkshim with the SteamVR compat layer, Steam's bundled libvulkan redirected to the
# shim. Without it vkCreateInstance fails (-9), every SetOverlayTexture fails and the SteamVR
# dashboard panel stays empty. Set for the whole client: Steam verifies its files
# (BVerifyInstalledFiles), so steamwebhelper.sh cannot carry it. QUEST1_STEAM_VR=0 turns it off.
if [ "${QUEST1_STEAM_VR:-0}" = 1 ]; then
	V=/usr/local/lib/quest1-vk-steam
	export LD_LIBRARY_PATH=$V:$LD_LIBRARY_PATH
	export LD_PRELOAD=/opt/hybris/lib/libbionictls.so:$V/libquest1_vkredirect.so${LD_PRELOAD:+:$LD_PRELOAD}
	export QUEST1_VK_REDIRECT=$V/libvulkan.so.1 QUEST1_VKSHIM_WSI=1 QUEST1_STEAMVR_COMPAT=1
	# Linux games for PCs in Vulkan (docs/games-scouting.md, "FEX guest Vulkan on the Adreno"). Steam's FEX tool drops
	# LD_PRELOAD and keeps LD_AUDIT, and our library for Meta's driver is that audit library. It is not exported here:
	# that mapped it into Steam, the web helpers and Encore (2026-12-28 review). A wrapper of the tool sets it, and
	# turns the Vulkan thunk on where Steam gives no choice: it empties STEAM_COMPAT_FEX_CONFIG at each launch, so an
	# export here never came through (2026-12-28: compat_log had "STEAM_COMPAT_FEX_CONFIG = ", the guest was on llvmpipe).
	# Valve's script keeps its bytes, beside the wrapper, and runs. It is at its own place wherever such a game cannot
	# start anyway, without the x86 libraries: no file of Steam's is touched there.
	fextool=$S/steamapps/common/FEX-Emu/fex-compat-tool
	fexreal=$fextool.quest1-real
	if [ ! -e /usr/share/guestos/fex-mesa ]; then
		if grep -qs quest1-fextls "$fextool"; then
			[ -x "$fexreal" ] && mv -f "$fexreal" "$fextool"
		else
			rm -f "$fexreal"
		fi
	elif [ -x "$fextool" ]; then
		# Without the marker it is Valve's, at the first start or after Steam updated or
		# repaired it: that one is kept from now on, in place of the older (2026-12-30: an
		# update went back to the script of the first day). Copied beside, then moved: when
		# the copy fails, Valve's new script stays where it is and runs without the wrapper.
		ours=1
		if ! grep -q quest1-fextls "$fextool"; then
			cp -p "$fextool" "$fexreal.new" && mv -f "$fexreal.new" "$fexreal" || ours=
		fi
		# Rewrite the wrapper on each Steam start. A wrapper already marked
		# quest1-fextls would otherwise keep an older copy.
		if [ -n "$ours" ] && [ -x "$fexreal" ] && ! grep -q quest1-fextls "$fexreal"; then
			if cat > "$fextool.quest1-new" <<'WRAP'
#!/bin/sh
# quest1-fextls: LD_AUDIT for this FEX helper only.
real=$(dirname "$0")/fex-compat-tool.quest1-real
lib=
for p in /usr/local/lib/libquest1_fextls.so /run/host/usr/local/lib/libquest1_fextls.so; do
	if [ -r "$p" ]; then
		lib=$p
		break
	fi
done
if [ -n "$lib" ]; then
	export LD_AUDIT=$lib${LD_AUDIT:+:$LD_AUDIT}
fi
# Steam clears STEAM_COMPAT_FEX_CONFIG at launch. An empty value leaves the
# Vulkan thunk off, and the guest stays on llvmpipe.
if [ -z "${STEAM_COMPAT_FEX_CONFIG:-}" ]; then
	export STEAM_COMPAT_FEX_CONFIG=ThunksDB_Vulkan:1
fi
# The container hides /usr/local and shows it as /run/host/usr/local. The
# default compat layer path is under /usr/local, and a flat game uses the shim
# with no SteamVR layer.
# hybris opens libwayland-server by soname. Soldier replaces LD_LIBRARY_PATH
# with its override directories, which do not include the host server library
# (2026-12-28: vulkanplatform_wayland.so failed with the wrong ELF class).
# The audit library redirects that search to the host library. This path stays
# for a launch that is not rewritten by the container.
export LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/run/host/usr/local/lib/quest1-vk-steam:/usr/local/lib/quest1-fex-host:/run/host/usr/local/lib/quest1-fex-host${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export QUEST1_VKSHIM_LAYER=none
exec "$real" "$@"
WRAP
			then
				chmod 755 "$fextool.quest1-new" && mv -f "$fextool.quest1-new" "$fextool"
			fi
		fi
	fi
	# Proton's pressure-vessel hides host /system, /vendor and /apex. libhybris loads the
	# Adreno Vulkan driver from those trees (2026-12-27: without them the container's
	# vkCreateInstance failed and STRAFE died in dxgi.dll). /usr/local stays visible as
	# /run/host/usr/local; quest1_vkredirect maps the shim path there.
	# /opt/hybris: what a game preloads from there (src/steamgames/q1-proton)
	export PRESSURE_VESSEL_FILESYSTEMS_RO=/system:/vendor:/apex:/opt/hybris
fi
# Remote Play's hardware encoder (CGameStreamVideoStageV4L2 on /dev/video-enc0) through the msm_vidc translation
[ -f /usr/local/lib/libquest1_v4l2.so ] && export LD_PRELOAD=/usr/local/lib/libquest1_v4l2.so${LD_PRELOAD:+:$LD_PRELOAD}
# Remote Play from the headset is a spectator view: the PC's mouse, keyboard, cursor and gamepads stay out, and
# Steam's VR stream gets Monado's spectator frames instead of vrclient's OpenGL path that crashed it (src/rpspectator)
[ -f /usr/local/lib/libquest1_rpspectator.so ] &&
	export LD_PRELOAD=/usr/local/lib/libquest1_rpspectator.so${LD_PRELOAD:+:$LD_PRELOAD}
# Steam's UI renderers give the heap they freed back to the system (src/memtrim: ~250 MB five minutes after a start);
# first in the list, so its pthread_create wrapper comes before the others'
[ -f /usr/local/lib/libquest1_memtrim.so ] &&
	export LD_PRELOAD=/usr/local/lib/libquest1_memtrim.so${LD_PRELOAD:+:$LD_PRELOAD}
# Nobody logged in, the first-boot setup and the starts after it until the login: Steam starts once SteamVR is up. The other way round SteamVR connects in the middle of its start, which has no
# end that shows without a login: Steam quit and came back, and its welcome movie played twice, the first time over the
# boot animation (a fresh install, 2026-12-23; #156 is the same with a login).
users=/home/steamos/.local/share/Steam/config/loginusers.vdf
if { [ -e /etc/steamos-oobe-image ] || ! grep -qs '"AccountName"' "$users"; } && ! pgrep -x vrcompositor >/dev/null; then
	n=0
	while [ $n -lt 60 ] && ! pgrep -x vrcompositor >/dev/null; do sleep 0.5; n=$((n + 1)); done
	sleep 1
fi
# OpenGL on the GPU for the client and all that it starts, its games in their containers too (device/holo-freedreno.sh, which has the
# environment that takes; docs/freedreno-kgsl.md). After the paths above: it adds its own behind them. QUEST1_FREEDRENO=0 here
# keeps the system's llvmpipe, in a game's launch options for that game.
gl=/usr/local/bin/quest1-freedreno-run
[ -x $gl ] || gl=
# exit status 42 = "restart me" (after a self-update), as steam.sh handles it
while :; do
	args=("$@")
	# a downloaded client update is installed only without -skipinitialbootstrap (q1-steam-update). One try for each
	# version and boot: an installation that fails must not keep Steam from starting.
	tried=${XDG_RUNTIME_DIR:-/tmp}/q1-steam-update
	if v=$(/usr/local/bin/q1-steam-update) && [ "$(cat "$tried" 2>/dev/null)" != "$v" ]; then
		echo "$v" > "$tried"
		echo "steam-q1: installing the client update $v"
		args=()
		for a in "$@"; do [ "$a" = -skipinitialbootstrap ] || args+=("$a"); done
	fi
	$gl $S/steamrtarm64/steam "${args[@]}"
	rc=$?
	[ $rc -eq 42 ] || exit $rc
	echo "steam-q1: client asked for a restart"
done
EOF
chmod 755 /usr/local/bin/steam-q1

# DXVK-Sarek, when it is installed, as a compatibility tool of its own. Steam's Proton
# folder stays untouched: a bind mount there left Steam unable to replace that Proton
# (EBUSY, 2026-12-27). Without Sarek's DLLs (src/steamgames/dxvk, in a release's archive) this
# only takes down a bind mount an earlier start left behind. 32-bit games load i386-windows.
# Steam reads the list of tools as it starts, and gets Proton itself with the first Windows game: the tool was missing until
# the next start of Steam, and that game ran without our settings (worn, 2026-12-29). So it is there from the start, without
# Proton's files, and q1-steamui-patch has it filled (--if-new, as Steam's user) once Steam has Proton, or a new version of it. The
# same program makes it what a Windows game runs with, unless somebody chose another.
cat > /usr/local/bin/quest1-sarek-tool <<'EOF'
#!/bin/sh
# Proton reads DXVK from the directory of the proton script it was started with
# (os.path.dirname(sys.argv[0])). The script is copied, and only the path down to the
# DXVK folders is a real directory: a symlink there would send Proton back to its own
# DLLs. Everything else is a symlink. A recursive walk is not used: the shell function
# reused its loop variables, and the walk left __pycache__ and linked Proton's top level
# into it until the path was too long (2026-12-27).
set -eu
STEAM=/home/steamos/.local/share/Steam
SAREK=/usr/local/share/quest1/dxvk-sarek
GAMES=/usr/local/share/quest1/games
LISTED=$STEAM/compatibilitytools.d/quest1-sarek
TOOL=$STEAM/.quest1-sarek.new # made here and put in place whole: Steam and a game may be reading the other
MODS=$STEAM/compatibilitytools.d/quest1-sarek-mods # the second entry in Steam's list: the same, with the mods

# A failure here (disk full, a missing file, a read error, the unit's time limit) costs only this tool, never Steam: say
# so once in the journal. Steam lists a tool by its compatibilitytool.vdf, written last but perhaps cut short (disk
# full): remove it. The next start makes the whole tool again. The folder made by root goes back to Steam's user.
report() {
	rc=$?
	[ "$rc" -ne 0 ] || return 0
	echo "quest1-sarek-tool: failed (status $rc), no \"Proton with DXVK-Sarek\" until a later Steam start" >&2
	[ "${1:-}" = --if-new ] || rm -f "$LISTED/compatibilitytool.vdf" "$MODS/compatibilitytool.vdf" || true
	rm -rf "$TOOL" || true
	[ ! -d "${LISTED%/*}" ] || chown steamos:steamos "${LISTED%/*}" || true
}
trap 'report "${1:-}"' EXIT
trap 'exit 124' HUP INT TERM

unmount_old() {
	for P in "$STEAM"/steamapps/common/Proton*; do
		for SUB in aarch64-windows i386-windows; do
			for n in dxgi d3d11 d3d10core d3d9 d3d8; do
				M="$P/files/lib/wine/dxvk/$SUB/$n.dll"
				if findmnt -n --mountpoint "$M" >/dev/null; then
					umount "$M" || true
				fi
			done
		done
	done
}

# Symlink each name in src into dst, and leave a name that is already there.
link_missing() {
	src=$1
	dst=$2
	mkdir -p "$dst"
	for path in "$src"/*; do
		[ -e "$path" ] || [ -L "$path" ] || continue
		name=${path##*/}
		if [ -e "$dst/$name" ] || [ -L "$dst/$name" ]; then
			continue
		fi
		ln -sfn "$path" "$dst/$name"
	done
}

# Sarek's Direct3D DLLs are copies. openvr_api_dxvk.dll stays Proton's.
fill_dxvk() {
	arch=$1
	src=$PROTON/files/lib/wine/dxvk/$arch
	dst=$TOOL/files/lib/wine/dxvk/$arch
	mkdir -p "$dst"
	for path in "$src"/*; do
		[ -e "$path" ] || [ -L "$path" ] || continue
		base=${path##*/}
		case "$base" in
		dxgi.dll|d3d11.dll|d3d10core.dll|d3d9.dll|d3d8.dll)
			dll=$SAREK/$arch/$base
			if [ -f "$dll" ]; then
				cp "$dll" "$dst/$base"
			else
				ln -sfn "$path" "$dst/$base"
			fi
			;;
		*) ln -sfn "$path" "$dst/$base" ;;
		esac
	done
}

# The whole tool, from the Proton there is.
fill() {
	mkdir -p "$TOOL/files/lib/wine/dxvk/aarch64-windows" "$TOOL/files/lib/wine/dxvk/i386-windows"
	cp "$PROTON/proton" "$TOOL/proton"
	cp "$PROTON/toolmanifest.vdf" "$TOOL/toolmanifest.vdf"
	chmod 755 "$TOOL/proton"
	# What a game needs on this headset is set by q1-proton, which then starts Proton's script (src/steamgames)
	if [ -f "$GAMES/q1-proton" ]; then
		cp "$GAMES/q1-proton" "$TOOL/q1-proton"
		chmod 755 "$TOOL/q1-proton"
		sed 's|"/proton |"/q1-proton |' "$PROTON/toolmanifest.vdf" > "$TOOL/toolmanifest.vdf"
	fi
	# A real __pycache__, so Python does not write bytecode into Steam's Proton folder.
	if [ -d "$PROTON/__pycache__" ]; then
		mkdir -p "$TOOL/__pycache__"
		link_missing "$PROTON/__pycache__" "$TOOL/__pycache__"
	fi
	link_missing "$PROTON" "$TOOL"
	link_missing "$PROTON/files" "$TOOL/files"
	link_missing "$PROTON/files/lib" "$TOOL/files/lib"
	link_missing "$PROTON/files/lib/wine" "$TOOL/files/lib/wine"
	link_missing "$PROTON/files/lib/wine/dxvk" "$TOOL/files/lib/wine/dxvk"
	fill_dxvk aarch64-windows
	fill_dxvk i386-windows
	[ ! -f "$PROTON/version" ] || cp "$PROTON/version" "$TOOL/made-from"
}

[ "${1:-}" = --if-new ] || unmount_old
[ -f "$SAREK/aarch64-windows/dxgi.dll" ] && [ -f "$SAREK/i386-windows/d3d9.dll" ] || exit 0
PROTON=
for P in "$STEAM"/steamapps/common/Proton*; do
	# (the one for arm64: Steam can have others, for x86)
	[ -x "$P/proton" ] && [ -d "$P/files/lib/wine/dxvk/aarch64-windows" ] && PROTON=$P
done
# whole: "4", or "6" with an update that has not begun
if [ -n "$PROTON" ] && [ -f "$STEAM/steamapps/appmanifest_4628740.acf" ] &&
	! grep -q '"StateFlags"[[:space:]]*"[46]"' "$STEAM/steamapps/appmanifest_4628740.acf"; then
	[ "${1:-}" != --if-new ] || exit 0
	PROTON=
fi
if [ "${1:-}" = --if-new ]; then
	[ -n "$PROTON" ] || exit 0
	! cmp -s "$PROTON/version" "$LISTED/made-from" || exit 0
fi
rm -rf "$TOOL"
if [ -n "$PROTON" ]; then
	fill
elif [ -f "$GAMES/q1-proton" ]; then
	# Steam reads this as it starts too: what Proton 11.0-3's has, so that the runtime it wants comes with it
	mkdir -p "$TOOL"
	cp "$GAMES/q1-proton" "$TOOL/q1-proton"
	chmod 755 "$TOOL/q1-proton"
	cat > "$TOOL/toolmanifest.vdf" <<'VDF'
"manifest"
{
  "version" "2"
  "commandline" "/q1-proton %verb%"
  "require_tool_appid" "4185400"
  "use_sessions" "1"
  "compatmanager_layer_name" "proton"
}
VDF
else
	exit 0
fi
cat > "$TOOL/compatibilitytool.vdf" <<'VDF'
"compatibilitytools"
{
  "compat_tools"
  {
    "quest1-sarek"
    {
      "install_path" "."
      "display_name" "Proton with DXVK-Sarek (anti-cheat friendly)"
      "from_oslist" "windows"
      "to_oslist" "linux"
    }
  }
}
VDF
chown -R steamos:steamos "$TOOL"
mkdir -p "${LISTED%/*}"
chown steamos:steamos "${LISTED%/*}"
rm -rf "$TOOL.old"
[ ! -e "$LISTED" ] || mv "$LISTED" "$TOOL.old"
mv "$TOOL" "$LISTED"
rm -rf "$TOOL.old"
# The second entry. The mod is code inside the game, which an anti-cheat may object to: the entry above, which a game gets unless somebody
# chooses another, leaves it out, and this one asks for it (QUEST1_MODS=1). It is only that: q1-proton and Proton are the other folder's.
if [ -f "$LISTED/q1-proton" ]; then
	mkdir -p "$MODS"
	printf '#!/bin/sh\nQUEST1_MODS=1 exec "$(dirname "$0")/../quest1-sarek/q1-proton" "$@"\n' > "$MODS/q1-proton-mods"
	chmod 755 "$MODS/q1-proton-mods"
	sed 's|"/q1-proton |"/q1-proton-mods |' "$LISTED/toolmanifest.vdf" > "$MODS/toolmanifest.vdf"
	sed -e 's|"quest1-sarek"|"quest1-sarek-mods"|' -e 's|(anti-cheat friendly)|(with mods)|' "$LISTED/compatibilitytool.vdf" > "$MODS/compatibilitytool.vdf"
	chown -R steamos:steamos "$MODS"
else
	rm -rf "$MODS"
fi
EOF
chmod 755 /usr/local/bin/quest1-sarek-tool
rm -f /usr/local/bin/quest1-bind-sarek
# The `steam` command: hands a steam:// link to the Steam that runs, as SteamOS's own does. Holo has no such command for arm64
# (only its x86 `steam` package brings one), and what calls it (the power button, steamos-add-to-steam) did nothing on an installed
# headset (2026-12-23). -ifrunning: it never starts a second Steam, steam.service is the one that starts it.
# Most links are answered by Steam's pages, the power button's too, and beside a PC game these stand still: they are let go on first
# (as src/memguard/q1_menuhold.h's menuhold_wake() does: the file first, so that q1-memguard does not stop them again in between).
cat > /usr/local/bin/steam <<'EOF'
#!/bin/sh
touch /run/user/1000/quest1-menus-wake 2>/dev/null
G=/sys/fs/cgroup/system.slice
kill -CONT $(cat $G/steam.service/webui/cgroup.procs $G/quest1-frame-dashboard.service/webui/cgroup.procs 2>/dev/null) 2>/dev/null
S=$HOME/.local/share/Steam
export LD_LIBRARY_PATH="$S/steamrtarm64"
exec "$S/steamrtarm64/steam" -ifrunning "$@"
EOF
chmod 755 /usr/local/bin/steam
install -m 755 "$(dirname "$0")/q1-steam-update.sh" /usr/local/bin/q1-steam-update

# --- webhelper GPU process on the Adreno ----------------------------------------------------------
cat > /usr/local/bin/steam-webhelper-gpu <<'EOF'
#!/bin/sh
# GPU process launcher for the Steam webhelper (STEAM_CEF_GPU_CMD_PREFIX, set by steam-q1; Steam
# quotes the value, so it is found through PATH as the symlink literally named "'steam-webhelper-gpu'").
# Chromium/ANGLE on the Adreno 540 via libhybris: ANGLE's Vulkan backend, X11 presentation by
# quest1_vkshim (QUEST1_VKSHIM_WSI), ANGLE's dlopen of its bundled libvulkan redirected to the shim.
# ANGLE features for the Adreno 512.555 blob: its vertex-binding-stride dynamic state draws nothing
# (supportsExtendedDynamicState off), flipped vkCmdBlitImage is wrong (disableFlippingBlitWithCommand).
# Stencil-based drawing is broken on it too: Skia's stencil-then-cover filled SVG icons over their
# bounding box (most Steam UI icons of 32 px and more showed as squares/blobs); Chromium's
# avoid_stencil_buffers workaround makes Skia draw them from coverage masks instead.
# GPU memory: Chromium's default budget made this process map ~1.5 GB of KGSL memory, which the
# 3.8 GB shared CPU/GPU RAM cannot afford next to SteamVR (swap storms, SSH timeouts): capped. At 192 MB Skia could not
# keep its scratch textures and allocated ~2.7 new full-page (12 MB) ones a frame of Steam's VR pages; at 384 under one.
# Readback: Chromium reads every frame of Steam's off-screen (VR) pages back; the blob's "cached coherent" memory is
# write-combined (~220 MB/s CPU reads), QUEST1_VKSHIM_CACHED_READBACK gives ANGLE its really cached type instead.
# QUEST1_VKSHIM_MAX_INFLIGHT: at most 4 submissions waiting for the GPU (quest1_wsi_x11.c): without it 17-20 waited
# behind vrcompositor, Steam reacted seconds late and the GPU memory held for them ran the RAM out (2026-11-08).
# Rasterization without MSAA (--gpu-rasterization-msaa-sample-count=0): Steam's VR page drew 15.1 -> 16.4 frames a
# second with an animation on it (2026-11-17, GPU submissions of this process); the GPU is what bounds it.
# QUEST1_VKSHIM_NO_MUTABLE (images without the mutable-format flag, so the Adreno blob compresses them: the VR page's
# GPU frame 24 -> 11-12 ms) and QUEST1_VKSHIM_MEM_CACHE (freed allocations of 1 MB and more kept for reuse): the VR
# page 8.8-11.1 -> 18.0-20.5 fps, vrcompositor still 71.5 (2026-12-02). Taken off on 2026-11-17 for a corruption that
# was the V4L2 shim's stale fds (fixed that day); back on 2026-12-02 with the shim logging any view of such an image
# in another format (none seen): docs/steam-gpu.md.
# Extra GPU process args: QUEST1_STEAM_GPU_ARGS. See docs/steam-gpu.md.
V=/usr/local/lib/quest1-vk-steam
export LD_LIBRARY_PATH=$V${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export LD_PRELOAD=/opt/hybris/lib/libbionictls.so:$V/libquest1_vkredirect.so${LD_PRELOAD:+:$LD_PRELOAD}
export QUEST1_VKSHIM_WSI=1 QUEST1_VKSHIM_LAYER=none QUEST1_VK_REDIRECT=$V/libvulkan.so.1 QUEST1_VKSHIM_CACHED_READBACK=1 \
	QUEST1_VKSHIM_MAX_INFLIGHT=4 QUEST1_VKSHIM_NO_MUTABLE=1 QUEST1_VKSHIM_MEM_CACHE=1
exec "$@" --use-angle=vulkan --disable-angle-features=supportsExtendedDynamicState \
	--enable-angle-features=disableFlippingBlitWithCommand --avoid_stencil_buffers \
	--force-gpu-mem-available-mb=384 --force-gpu-mem-discardable-limit-mb=64 \
	--gpu-rasterization-msaa-sample-count=0 $QUEST1_STEAM_GPU_ARGS
EOF
chmod 755 /usr/local/bin/steam-webhelper-gpu
ln -sfn steam-webhelper-gpu "/usr/local/bin/'steam-webhelper-gpu'"

if [ -n "$VKSRC" ]; then
	V=/usr/local/lib/quest1-vk-steam
	mkdir -p $V
	# -z nodelete: Chromium unloads Vulkan after probing it and loads it again for ANGLE; a second
	# copy of the shim would find the hybris loader already initialized by the first one
	gcc -std=gnu11 -O2 -Wall -Wno-unused-parameter -fPIC -shared -fvisibility=hidden \
		-Wl,-soname,libvulkan.so.1 -Wl,-z,nodelete -o $V/libvulkan.so.1 \
		"$VKSRC/quest1_vkshim.c" "$VKSRC/quest1_vkshim_bc.c" "$VKSRC/quest1_wsi_x11.c" -ldl -lpthread -lxcb -lxcb-shm
	gcc -std=gnu11 -O2 -Wall -fPIC -shared -o $V/libquest1_vkredirect.so "$VKSRC/quest1_vkredirect.c" -ldl
	# FEX drops LD_PRELOAD. This audit library keeps a FEX guest on a usable thread pointer.
	if [ -f "$VKSRC/../fextls/quest1_fextls.c" ]; then
		gcc -std=gnu11 -O2 -Wall -fPIC -shared -o /usr/local/lib/libquest1_fextls.so \
			"$VKSRC/../fextls/quest1_fextls.c" -ldl -lpthread
	fi
fi
# hybris opens these by soname. The FEX helper puts this directory on the library
# path. The symlink target is the container view of the host library: the helper
# runs inside Soldier, where /run/host is the host root. Made here, as root:
# steam-q1 runs as steamos and cannot write /usr/local/lib.
mkdir -p /usr/local/lib/quest1-fex-host
ln -sfn /run/host/usr/lib/libwayland-server.so.0 /usr/local/lib/quest1-fex-host/libwayland-server.so.0
ln -sfn /run/host/usr/lib/libwayland-egl.so.1 /usr/local/lib/quest1-fex-host/libwayland-egl.so.1

if [ -n "$V4L2SRC" ]; then
	gcc -std=gnu11 -O2 -Wall -fPIC -shared -fvisibility=hidden -o /usr/local/lib/libquest1_v4l2.so \
		"$V4L2SRC/quest1_v4l2.c" "$V4L2SRC/quest1_vdec.c" "$V4L2SRC/quest1_streamclient.c" "$V4L2SRC/quest1_vrlink.c" -lpthread -lm
	gcc -std=gnu11 -O2 -Wall -fPIC -shared -fvisibility=hidden -o /usr/local/lib/libquest1_angle_egl.so \
		"$V4L2SRC/quest1_angle_egl.c" -ldl
	gcc -std=gnu11 -O2 -Wall -fPIC -shared -fvisibility=hidden -o /usr/local/lib/libquest1_streamdrm.so \
		"$V4L2SRC/quest1_streamdrm.c"
	gcc -std=gnu11 -O2 -Wall -fPIC -shared -fvisibility=hidden -o /usr/local/lib/libquest1_streamovr.so \
		"$V4L2SRC/quest1_streamovr.c" -ldl -lpthread
	gcc -std=gnu11 -O2 -Wall -fPIC -shared -fvisibility=hidden -o /usr/local/lib/libquest1_vlcfix.so \
		"$V4L2SRC/quest1_vlcfix.c" -ldl
fi
# Steam's stream client (Steam Link) draws with ANGLE, on the GPU: these are its libEGL.so.1 and libGL.so.1, in a
# directory only that process has in its library path (src/v4l2shim/quest1_streamclient.c). Its libdrm.so.2 there
# is a display that exists in name only (src/v4l2shim/quest1_streamdrm.c): the client offers a video codec to the
# PC only when it finds a DRM display next to the V4L2 decoder, and makes the decoder's frame buffers on it. Its
# libopenvr_api.so there passes everything to Valve's but DestroyOverlay of its dashboard overlay, left to the client's
# exit (src/v4l2shim/quest1_streamovr.c: vrcompositor 2.19.3 frees that overlay's texture twice otherwise).
if [ -f /usr/local/lib/libquest1_angle_egl.so ]; then
	mkdir -p /usr/local/lib/quest1-streamclient
	ln -sfn ../libquest1_angle_egl.so /usr/local/lib/quest1-streamclient/libEGL.so.1
	ln -sfn ../libquest1_angle_egl.so /usr/local/lib/quest1-streamclient/libGL.so.1
	[ -f /usr/local/lib/libquest1_streamdrm.so ] &&
		ln -sfn ../libquest1_streamdrm.so /usr/local/lib/quest1-streamclient/libdrm.so.2
	[ -f /usr/local/lib/libquest1_streamovr.so ] &&
		ln -sfn ../libquest1_streamovr.so /usr/local/lib/quest1-streamclient/libopenvr_api.so
	# Steam's browser process hands its VR pages to SteamVR through the same ANGLE (on the GPU instead of Mesa's
	# llvmpipe, docs/steam-gpu.md): the same two names, in a directory of its own (libcef can't link with that libdrm)
	mkdir -p /usr/local/lib/quest1-steambrowser
	ln -sfn ../libquest1_angle_egl.so /usr/local/lib/quest1-steambrowser/libEGL.so.1
	ln -sfn ../libquest1_angle_egl.so /usr/local/lib/quest1-steambrowser/libGL.so.1
fi
# Hardware video decoding for a program that uses FFmpeg's V4L2 decoders (h264_v4l2m2m, hevc_v4l2m2m): the same
# library turns their calls into what the venus decoder takes (src/v4l2shim/quest1_vdec.c). For example
#   q1-hwdec ffmpeg -c:v h264_v4l2m2m -i film.mp4 ...    q1-hwdec vlc --avcodec-codec=h264_v4l2m2m film.mp4
cat > /usr/local/bin/q1-hwdec <<'EOF'
#!/bin/sh
exec env LD_PRELOAD=/usr/local/lib/libquest1_v4l2.so${LD_PRELOAD:+:$LD_PRELOAD} "$@"
EOF
chmod 755 /usr/local/bin/q1-hwdec
# VLC's launcher: the hardware decoder when the file it is opened with is one venus decodes (8-bit progressive
# H.264 or HEVC), plain VLC otherwise. VLC's --avcodec-codec names one decoder and libavcodec does not fall back
# from one decoder to another, so the choice is made here, before VLC starts. A stream of another codec played later
# in the same VLC is decoded in software (VLC ignores the name then). With the hardware decoder VLC also gets
# libquest1_vlcfix.so: the timestamps VLC's libavcodec 58 needs for it (src/v4l2shim/quest1_vlcfix.c; without it
# no picture was shown, 2026-12-05). The video goes out through plain X11 (xcb_x11), not VLC's default OpenGL output:
# apps run on Steam's X display (:1, Xvfb), where OpenGL is Mesa's llvmpipe on the CPU. 2026-12-05, 1080p60 HEVC,
# 12 s: OpenGL 250 % of a core and 507 late frames (also in software decoding), xcb_x11 57 % and none.
cat > /usr/local/bin/q1-vlc <<'EOF'
#!/bin/bash
hw=
if [ -w /dev/video32 ] && [ -f /usr/local/lib/libquest1_v4l2.so ]; then
	for a in "$@"; do
		case $a in -*) continue ;; esac
		f=${a#file://}
		[ "$f" != "$a" ] && printf -v f '%b' "${f//%/\\x}" # a file URL: percent-decoded
		[ -f "$f" ] || continue
		IFS=, read -r codec w h pix field < <(ffprobe -v error -select_streams v:0 \
			-show_entries stream=codec_name,width,height,pix_fmt,field_order -of csv=p=0 "$f" 2>/dev/null)
		case $pix in yuv420p | yuvj420p) ;; *) break ;; esac
		case $field in progressive | unknown | "") ;; *) break ;; esac
		[ "${w:-0}" -le 4096 ] && [ "${h:-0}" -le 2304 ] || break
		case $codec in h264 | hevc) hw=${codec}_v4l2m2m ;; esac
		break
	done
fi
[ -n "$hw" ] && [ -f /usr/local/lib/libquest1_vlcfix.so ] &&
	exec env LD_PRELOAD=/usr/local/lib/libquest1_vlcfix.so${LD_PRELOAD:+:$LD_PRELOAD} \
		/usr/local/bin/q1-hwdec /usr/bin/vlc --vout=xcb_x11 --avcodec-codec=$hw "$@"
exec /usr/bin/vlc --vout=xcb_x11 "$@"
EOF
chmod 755 /usr/local/bin/q1-vlc
if [ -f /usr/share/applications/vlc.desktop ]; then
	mkdir -p /usr/local/share/applications
	sed 's|^Exec=/usr/bin/vlc|Exec=/usr/local/bin/q1-vlc|' /usr/share/applications/vlc.desktop \
		> /usr/local/share/applications/vlc.desktop
fi
if [ -n "$RPSRC" ]; then
	gcc -std=gnu11 -O2 -Wall -fPIC -shared -fvisibility=hidden -o /usr/local/lib/libquest1_rpspectator.so \
		"$RPSRC/quest1_rpspectator.c" "$RPSRC/quest1_overlayview.c" -ldl -lpthread
fi
if [ -n "$MTSRC" ]; then
	gcc -std=gnu11 -O2 -Wall -Wextra -fPIC -shared -fvisibility=hidden -o /usr/local/lib/libquest1_memtrim.so.new \
		"$MTSRC/quest1_memtrim.c" -ldl -lpthread
	mv /usr/local/lib/libquest1_memtrim.so.new /usr/local/lib/libquest1_memtrim.so
fi
if [ -n "$SCSRC" ]; then
	gcc -std=gnu11 -O3 -Wall -o /usr/local/bin/q1screencast "$SCSRC/q1screencast.c" \
		$(pkg-config --cflags --libs libpipewire-0.3 libsystemd x11 xext xdamage xfixes)
fi
# Remote Play's capture: the ScreenCast portal backend for :1 (src/q1screencast), so Steam takes the screen through
# PipeWire instead of reading it back with OpenGL on llvmpipe. Started by D-Bus when a client asks the portal; the
# portal (xdg-desktop-portal, XDG_CURRENT_DESKTOP unset) reads /etc/xdg-desktop-portal/portals.conf, where only
# ScreenCast changes: the rest stays on gtk, as before (no "*": it would wake the KDE backend).
cat > /usr/share/xdg-desktop-portal/portals/quest1.portal <<'EOF'
[portal]
DBusName=org.freedesktop.impl.portal.desktop.quest1
Interfaces=org.freedesktop.impl.portal.ScreenCast;
EOF
mkdir -p /etc/xdg-desktop-portal
cat > /etc/xdg-desktop-portal/portals.conf <<'EOF'
[preferred]
default=gtk
org.freedesktop.impl.portal.ScreenCast=quest1
EOF
cat > /usr/share/dbus-1/services/org.freedesktop.impl.portal.desktop.quest1.service <<'EOF'
[D-BUS Service]
Name=org.freedesktop.impl.portal.desktop.quest1
Exec=/usr/local/bin/q1screencast
SystemdService=q1screencast.service
EOF
cat > /etc/systemd/user/q1screencast.service <<'EOF'
[Unit]
Description=ScreenCast portal backend for the Steam client's X screen (:1)

[Service]
Type=dbus
BusName=org.freedesktop.impl.portal.desktop.quest1
Environment=DISPLAY=:1
ExecStart=/usr/local/bin/q1screencast
EOF
# the venus encoder and decoder under the Frame's names (msm_vidc's nodes are video32 = decoder, video33 =
# encoder; their sysfs name is empty); the video group (steamos) already has them. The stream client looks for
# /dev/video-dec<n> first, then asks every /dev/video<n> what it is (a kernel warning for each camera node).
cat > /etc/udev/rules.d/70-quest1-video.rules <<'EOF'
SUBSYSTEM=="video4linux", KERNEL=="video33", SYMLINK+="video-enc0"
SUBSYSTEM=="video4linux", KERNEL=="video32", SYMLINK+="video-dec0"
EOF
# 2026-12-18: /usr/lib/udev/rules.d/60-persistent-v4l.rules runs `v4l_id` on every video node. On video32/33
# that open waits for the venus firmware (it comes ~60 s into boot; device/holo-bootsplash.sh), udev kills the
# worker after 3 min, and the rest of that file - and our 70 rule after it - never ran: no /dev/video-dec0 or
# video-enc0 and the nodes stayed root-only. quest1-video-nodes then sat out its full 60 s ceiling and SteamVR
# and Steam started at 65.5 s and 85.4 s (boot trace 2026-12-18). A rule file of the same name in /etc wins
# over /usr/lib: copy the system rule, skip the two venus nodes (they use none of v4l_id's variables or links),
# and skip v4l_id on the camera nodes too: it raises a kernel WARNING stack dump per node (2026-12-18).
cat > /etc/udev/rules.d/60-persistent-v4l.rules <<'EOF'
# Override of /usr/lib/udev/rules.d/60-persistent-v4l.rules by device/holo-steam-session.sh: video32/video33 skip
# the whole file (v4l_id's open blocks the udev event on the venus firmware), and the camera/JPEG/video nodes
# skip v4l_id too: its QUERYCAP on them raises a kernel WARNING with a full stack dump each (msm_jpegdma and
# the empty-caps camera drivers; 2026-12-18: 5 nodes dumped stacks around 5.9 s while units were starting).
# Nothing here uses v4l_id's ID_V4L_* vars; path_id and /dev/v4l/by-path still run below.
ACTION=="remove", GOTO="persistent_v4l_end"
SUBSYSTEM!="video4linux", GOTO="persistent_v4l_end"
ENV{MAJOR}=="", GOTO="persistent_v4l_end"
KERNEL=="video32|video33", GOTO="persistent_v4l_end"
KERNEL=="video*", GOTO="persistent_v4l_no_id"

IMPORT{program}="v4l_id $devnode"
LABEL="persistent_v4l_no_id"

SUBSYSTEMS=="usb", IMPORT{builtin}="usb_id"
KERNEL=="video*", ENV{ID_SERIAL}=="?*", SYMLINK+="v4l/by-id/$env{ID_BUS}-$env{ID_SERIAL}-video-index$attr{index}"

# check for valid "index" number
TEST!="index", GOTO="persistent_v4l_end"
ATTR{index}!="?*", GOTO="persistent_v4l_end"

IMPORT{builtin}="path_id"
KERNEL=="video*|vbi*", ENV{ID_PATH}=="?*",                   SYMLINK+="v4l/by-path/$env{ID_PATH}-video-index$attr{index}"
KERNEL=="video*|vbi*", ENV{ID_PATH_WITH_USB_REVISION}=="?*", SYMLINK+="v4l/by-path/$env{ID_PATH_WITH_USB_REVISION}-video-index$attr{index}"
KERNEL=="audio*",      ENV{ID_PATH}=="?*",                   SYMLINK+="v4l/by-path/$env{ID_PATH}-audio-index$attr{index}"
KERNEL=="audio*",      ENV{ID_PATH_WITH_USB_REVISION}=="?*", SYMLINK+="v4l/by-path/$env{ID_PATH_WITH_USB_REVISION}-audio-index$attr{index}"

LABEL="persistent_v4l_end"
EOF
ln -sfn video33 /dev/video-enc0
ln -sfn video32 /dev/video-dec0
# 2026-12-18: make the aliases and group video access here once the nodes exist, instead of waiting for udev: a
# stalled udev event or a slow v4l_id must not gate Steam. udev still applies the same 70 rule and default video
# group when it gets there.
cat > /usr/local/bin/q1-video-nodes <<'EOF'
#!/bin/bash
# 2026-12-11: Steam was still waiting at 62 s into boot. A completed udev event
# is neither required nor sufficient: check both aliases with Steam's access.
ready() {
	for pair in dec0:32 enc0:33; do
		node=/dev/video-${pair%:*}
		[[ -c "$node" && "$node" -ef "/dev/video${pair#*:}" &&
		   -r "$node" && -w "$node" ]] || return 1
	done
}
case $1 in
check) ready; exit $? ;;
wait)
	while ! ready; do sleep 0.25; done
	exit 0 ;;
esac
as_steam() {
	setpriv --reuid=steamos --regid=steamos --init-groups -- "$0" "$1"
}
as_steam check && exit 0
# No udev trigger: on the venus nodes udev's v4l_id opens the node and blocks on the firmware, and a retriggered
# event would block the same way. Wait for the two char devices, then set them up ourselves (the service is root).
for i in {1..240}; do
	[[ -c /dev/video32 && -c /dev/video33 ]] && break
	sleep 0.25
done
chgrp video /dev/video32 /dev/video33 &&
	chmod 0660 /dev/video32 /dev/video33 &&
	ln -sfn video32 /dev/video-dec0 &&
	ln -sfn video33 /dev/video-enc0
as_steam check && exit 0
as_steam wait
EOF
chmod 755 /usr/local/bin/q1-video-nodes
cat > /etc/systemd/system/quest1-video-nodes.service <<'EOF'
[Unit]
Description=Video decoder and encoder nodes under their Frame names (usable without waiting on udev)
After=holo-android-blobs.service systemd-udev-trigger.service
Wants=holo-android-blobs.service
Before=steam.service

[Service]
Type=oneshot
RemainAfterExit=yes
# A ceiling only: the helper normally finishes in under a second once the nodes appear.
ExecStart=/usr/bin/timeout -k 2 60 /usr/local/bin/q1-video-nodes

[Install]
WantedBy=multi-user.target
EOF
# The Frame's vrdevice_path prints the node of one of its devices; Steam Link VR (vrlink) finds its decoder with
# `vrdevice_path video_decode` (popen) and gives up without one. Only the video nodes here: the other names it
# knows on the Frame (model, imu_sync_clk, ...) fail, as they did when the tool did not exist.
cat > /usr/local/bin/vrdevice_path <<'EOF'
#!/bin/sh
case $1 in
video_decode) printf /dev/video-dec0 ;;
video_encode) printf /dev/video-enc0 ;;
*) exit 1 ;;
esac
EOF
chmod 755 /usr/local/bin/vrdevice_path

# the GPU (kgsl) and ion for the render group (steamos); binder nodes are opened too (gralloc)
# 2026-12-20: vrserver tried Vulkan at 96 s, but udev gave render access to KGSL only around 196 s.
# Set the same permissions on the existing devtmpfs nodes before udev starts. Keep the rules for later events.
mkdir -p /etc/tmpfiles.d
# Our state in /tmp is not for systemd's daily clean-up, which takes what is older than 10 days: a headset that was off that long starts at the
# time of its last run, the network then sets the clock, and 15 minutes after the start each of these files looked old. Gone, the headset
# counts as worn on its table (no sleep), and a mains frequency that was chosen is forgotten (2026-12-24, by reading)
printf 'x /tmp/%s\n' 'quest1-*' 'q1*' steamvr > /etc/tmpfiles.d/quest1-tmp.conf
cat > /etc/tmpfiles.d/quest1-gpu.conf <<'EOF'
z /dev/kgsl-3d0 0660 root render -
z /dev/ion 0660 root render -
EOF
cat > /etc/udev/rules.d/70-quest1-gpu.rules <<'EOF'
# Adreno GPU (Android blob via libhybris) for members of render, e.g. the Steam webhelper GPU process
KERNEL=="kgsl-3d0", GROUP="render", MODE="0660"
KERNEL=="ion", GROUP="render", MODE="0660"
EOF
if [ ! -f /etc/udev/rules.d/60-quest1-binder.rules ]; then # also written by holo-monado.sh
	echo 'KERNEL=="binder|hwbinder|vndbinder", MODE="0666"' > /etc/udev/rules.d/60-quest1-binder.rules
	chmod 666 /dev/binder /dev/hwbinder /dev/vndbinder
fi
chgrp render /dev/kgsl-3d0 /dev/ion && chmod 660 /dev/kgsl-3d0 /dev/ion

cat > /etc/systemd/system/xvfb.service <<'EOF'
[Unit]
Description=Virtual X server for the Steam client (:1)

[Service]
ExecStartPre=/usr/bin/mkdir -p /run/xvfb
ExecStart=/usr/sbin/Xvfb :1 -screen 0 1280x720x24 -fbdir /run/xvfb -nolisten tcp
Restart=on-failure

[Install]
WantedBy=multi-user.target
EOF

# Valve's shared memory segments (/dev/shm/u1000-Shm_*, Steam's and SteamVR's IPC and Steam's 25 MiB VR overlay
# buffers) outlive the processes that made them when those exit or restart: 2026-11-16, 58 restarts of the stack left
# ~150 orphans, 1.5 GB of tmpfs (mostly pushed to zram, but kswapd has to get them there first). Run when Steam or
# SteamVR stops: remove the segments no process maps or holds open any more (older than a minute, so one being
# created and not yet mapped is left alone).
mkdir -p /usr/local/sbin
install -m 755 "$(dirname "$0")/q1-shmclean.py" /usr/local/sbin/q1-shmclean
# Also every 5 minutes (2026-12-01): when Steam stops, vrcompositor still maps the 25 MiB VR overlay buffers of the
# instance that stops, so the stop's clean leaves them, 2 x 25 MiB per Steam restart until the next stop.
cat > /etc/systemd/system/q1-shmclean.service <<'EOF'
[Unit]
Description=Remove Valve's orphaned shared memory segments

[Service]
Type=oneshot
Nice=10
ExecStart=/usr/local/sbin/q1-shmclean
EOF
cat > /etc/systemd/system/q1-shmclean.timer <<'EOF'
[Unit]
Description=Remove Valve's orphaned shared memory segments

[Timer]
OnBootSec=5min
OnUnitActiveSec=5min

[Install]
WantedBy=timers.target
EOF
systemctl daemon-reload
systemctl enable q1-shmclean.timer

# Steam as a Steam Frame (user, 2026-11-16: "frame mode"): steamclient.so takes the device for a Frame (gaming
# device type 5001: the library's compatibility ratings are the Frame's, `steam_frame_compat_category`) only when
# /proc/device-tree/compatible starts with "qcom" (ours: "qcom,apq8998-mtp") and /proc/device-tree/model starts with
# "SM8650" (the Frame's SoC; steamclient.so 0x1799e80, a prefix test at 0x1738580). On anything else it is 541,
# "SteamOS on other hardware", and the library shows SteamOS's ratings. steam.service sees this model in place of the
# real one ("vs1 pvt b (SDC)"); nothing else on the system does. Checked by calling that function in a test process
# (2026-11-16): 541 with the real model or a model merely containing "SM8650", 5001 with this one.
mkdir -p /usr/share/quest1
printf 'SM8650 (Oculus Quest vs1 as a Steam Frame)\0' > /usr/share/quest1/steam-dt-model

# Steam's settings and the system's updates: its helpers steamos-update and steamos-select-branch are
# device/holo-update.sh's (updates of this project's own, never Valve's image, which is for other hardware).

# The Frame's first-boot setup (OOBE). Steam shows it only on a "factory image": /etc/steamos-oobe-image exists
# (libtier0's Plat_IsSteamOS3FactoryImage; install-image.sh creates it on a fresh image). On a factory image the
# setup always runs and the login stays blocked, and at its end Steam writes "CompletedOOBEStage1" "1" to its
# registry, then reboots: on the Frame the day-one update installs a normal image then, without the file. Here
# nothing installs an image, so this removes the file once the setup is done: at boot before Steam, and at shutdown
# after Steam (Before= reverses then). Checked on the development headset (2026-11-29, the setup driven through
# Steam's DevTools, the reboot held back): controllers, language, time zone, network, update, then
# "SetOOBEComplete", "CompletedOOBEStage1" written at once, "Restarting PC" (logind Reboot).
cat > /usr/local/sbin/q1-oobe-done <<'EOF'
#!/bin/sh
# Quest 1 (holo-steam-session.sh): the Frame's first-boot setup is done, Steam leaves its factory-image mode
F=/etc/steamos-oobe-image
[ -e $F ] || exit 0
if grep -Eqs '"CompletedOOBEStage1"[[:space:]]+"1"' /home/steamos/.steam/registry.vdf; then
	rm -f $F && echo "q1-oobe-done: first-boot setup done, $F removed"
fi
exit 0
EOF
chmod 755 /usr/local/sbin/q1-oobe-done
cat > /etc/systemd/system/q1-oobe-done.service <<'EOF'
[Unit]
Description=Leave the first-boot setup's factory-image mode once the setup is done
Before=steam.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/q1-oobe-done
ExecStop=/usr/local/sbin/q1-oobe-done

[Install]
WantedBy=multi-user.target
EOF
systemctl enable q1-oobe-done.service

# Dependency lists cannot be shortened by a drop-in. Regenerate from the
# current vendor file on every reload. The normal generator directory loses
# to administrator units in /etc and retains vendor and local drop-ins.
mkdir -p /etc/systemd/system-generators
cat > /etc/systemd/system-generators/q1-user-sessions <<'EOF'
#!/bin/sh
unit=systemd-user-sessions.service
vendor=/usr/lib/systemd/system/$unit
[ -f "$vendor" ] || exit 0
# Keep home.mount, remote-fs and NSS ordering. Steam can start offline.
sed -E '/^[[:space:]]*After[[:space:]]*=/s/(=|[[:space:]])network[.]target([[:space:]]|$)/\1/' "$vendor" > "$1/$unit"
EOF
chmod 755 /etc/systemd/system-generators/q1-user-sessions

# 2026-12-20: logind stopped user@1000 10 s after the audio setup's short login ended.
# Steam needs its bus and PipeWire even with nobody logged in. Enable linger in the offline root.
mkdir -p /var/lib/systemd/linger
touch /var/lib/systemd/linger/steamos

cat > /etc/systemd/system/steam.service <<'EOF'
[Unit]
Description=Steam client (arm64, Big Picture)
Requires=xvfb.service
Wants=user@1000.service
# Steam can start offline while Wi-Fi connects.
# After holo-audio: when it makes the sound card it restarts the user's PipeWire if PipeWire already runs, and
# Steam's web helper never reconnects its audio after a PipeWire restart: Steam stays silent until it is restarted
# (docs/audio.md, 2026-12-16). Waiting for network-online.target used to keep Steam behind the audio setup; without
# it Steam would start ~0.3 s before the card is up (boot traces of PR #130, 2026-12-19), so the race is ordered here.
After=xvfb.service user@1000.service holo-audio.service

[Service]
User=steamos
# Steam's web processes get a cgroup of their own, limited while the dashboard is hidden so that the kernel compresses
# their memory first (q1-memguard, src/memguard/q1_webtrim.h); everything else, the games Steam starts included, stays
# in "main", never limited (2026-12-21)
Delegate=memory
DelegateSubgroup=main
# steamos needs gid 3003 (aid_inet) for IP sockets: the Android kernel has PARANOID_NETWORK
Environment=DISPLAY=:1 HOME=/home/steamos USER=steamos XDG_RUNTIME_DIR=/run/user/1000
# the user's session bus, as in a desktop session: the apps Steam starts ("+" menu) inherit Steam's environment, and
# without it every Flatpak failed ("Failed to get portal proxy": flatpak looks for a bus with dbus-launch)
Environment=DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus
ExecStartPre=+/usr/bin/install -d -o steamos -g steamos -m 700 /run/user/1000
# FEX looks for the x86 RootFS at /usr/share/guestos/fex-mesa. The tree lives on /userdata
# (it survives a system update); /usr is the version overlay, so the symlink is remade at each Steam start.
ExecStartPre=+/bin/sh -c 'mkdir -p /usr/share/guestos; if [ -d /userdata/fex/ArchLinux ]; then ln -sfn /userdata/fex/ArchLinux /usr/share/guestos/fex-mesa; fi'
# Refresh the Sarek compatibility tool and drop any bind mount left in Proton's folder.
# Missing Sarek is a no-op. The tool is unused until a game is set to run with it.
# Steam must start whatever happens to it: "-" ignores its status, and timeout ends a hang or a very slow copy well
# before systemd's start limit (90 s by default), which would fail the unit even with the "-".
ExecStartPre=-+/usr/bin/timeout -k 5 30 /usr/local/bin/quest1-sarek-tool
# a Steam Frame's device-tree model for Steam alone (above)
BindReadOnlyPaths=/usr/share/quest1/steam-dt-model:/sys/firmware/devicetree/base/model
# Steam's VR UI (SteamVR overlays from the webhelper's browser process, steam-q1 above). Steam's xcomposite composer
# is kept (QUEST1_STEAM_CEF_ARGS empty). The browser's OpenGL is Mesa llvmpipe: vrclient must not see its
# GL_EXT_memory_object/semaphore (llvmpipe can't import the Adreno's memory), so it takes its CPU fallback.
Environment=QUEST1_STEAM_VR=1 QUEST1_STEAM_CEF_ARGS=
Environment="MESA_EXTENSION_OVERRIDE=-GL_EXT_memory_object -GL_EXT_memory_object_fd -GL_EXT_semaphore -GL_EXT_semaphore_fd"
# Games inherit this: Proton's container must see the Android partitions libhybris loads (docs/games-scouting.md).
Environment=PRESSURE_VESSEL_FILESYSTEMS_RO=/system:/vendor:/apex:/opt/hybris
# -pipewire: Remote Play captures the screen through the ScreenCast portal (q1screencast above), not with OpenGL
# -skipinitialbootstrap, as the Frame's RUNSTEAM.sh: the client is already installed (the image's), so it starts
# without asking Valve's servers first and its first-boot setup (Wi-Fi, then login) runs offline. Without it a fresh
# install with no network yet stopped at "Steam needs to be online to update" and restarted every ~7 s (first
# outside install, 2026-11-21). The Frame's own preinstalled client has no install record either (package/ holds
# only "beta"): this flag is what lets it start.
# It also keeps Steam from installing the updates it downloads: steam-q1 leaves it out when one is ready.
ExecStart=/usr/local/bin/steam-q1 -gamepadui -steamos3 -steamdeck -steamframe -pipewire -skipinitialbootstrap
# Chromium makes its audio threads SCHED_RR 8 itself when RLIMIT_RTPRIO allows it (desktops grant it through rtkit).
# At 0 Steam's "Realtime AudioW" stayed a normal thread that waited longer for a CPU than it ran (0.99 s against
# 0.29 s six minutes after boot, up to 24 ms at once): its sounds crackled while the headset was busy (2026-11-08).
# Below Meta's tracking, SteamVR and Monado (48 and up); games started by Steam inherit it, as rtkit would allow.
# 40: Steam Link VR's client (vrlink) runs its network and decoding threads realtime (libquest1_v4l2 lowers its 80
# to 40); as normal threads they ran late and the PC held its encoder back (2026-11-11, src/v4l2shim/quest1_vrlink.c).
LimitRTPRIO=40
# -10: SteamVR 2.19's vrlink gives its network receive threads ("RXT<address>") nice -10 instead, with setpriority
# and then RealtimeKit, which cannot place a thread of Steam's container (pidns required but no pidfd provided). At
# LimitNICE=0 both failed and the threads stayed at nice 0 (2026-11-17). (Its slow decode that day was the decoder's
# clock, not this: src/v4l2shim/quest1_vdec.c keep_clock.)
LimitNICE=-10
# Steam exits with status 0 on its own (e.g. when SteamVR restarts); like a console session it must come back
Restart=always
# Recover the first clean exit quickly. Repeated exits keep the old five-second delay.
RestartSec=1s
RestartSteps=1
RestartMaxDelaySec=5s
# Steam saves and quits within ~2 s of SIGTERM; when part of it crashes on the way out, its crash
# reporter tries to upload the dump with the network already down and held power off and restart
# for 30 s (2026-11-03)
TimeoutStopSec=8
# Valve's shared memory left behind by Steam's processes (q1-shmclean above)
ExecStopPost=-+/usr/local/sbin/q1-shmclean

[Install]
WantedBy=multi-user.target
EOF

cat > /usr/local/bin/steam-screen <<'EOF'
#!/bin/sh
# steam-screen [width m] [distance m] [timeout s]: show the Steam screen in the headset.
# kill -USR1 $(pidof xscreen) recenters it in front of the current gaze.
exec /usr/local/bin/xr-run /usr/local/bin/xscreen /run/xvfb/Xvfb_screen0 "${1:-1.6}" "${2:-1.4}" "${3:-0}"
EOF
chmod 755 /usr/local/bin/steam-screen

cat > /etc/systemd/system/steam-screen.service <<'EOF'
[Unit]
Description=Steam screen in VR (OpenXR quad layer on Monado)
Requires=monado.service xvfb.service
After=monado.service xvfb.service steam.service

[Service]
ExecStart=/usr/local/bin/steam-screen
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

# Steam lists the system's desktop entries in its "+" menu: hide the desktop tools that come with
# the image (Avahi browsers, CMake, IBus preferences) and show
# nothing in the headset. Entries in /usr/local/share/applications take precedence over /usr/share
# ones; Hidden=true removes them.
mkdir -p /usr/local/share/applications
for a in avahi-discover bssh bvnc cmake-gui org.freedesktop.IBus.Setup; do
	printf '[Desktop Entry]\nType=Application\nName=%s\nHidden=true\n' "$a" > /usr/local/share/applications/$a.desktop
done

# The user's own services (xdg-desktop-portal-gtk: file choosers, settings for apps) open their windows on Steam's X
# display, like the apps Steam starts; q1apps shows them in the dashboard. Without DISPLAY the GTK portal failed
# ("cannot open display").
mkdir -p /etc/environment.d
echo DISPLAY=:1 > /etc/environment.d/quest1-display.conf

systemctl daemon-reload
systemctl enable xvfb.service steam.service steam-screen.service quest1-video-nodes.service
