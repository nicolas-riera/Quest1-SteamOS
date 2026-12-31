#!/bin/sh
# Freedreno (FD540) OpenGL / GLES over KGSL (/dev/kgsl-3d0): docs/freedreno-kgsl.md.
#
# Installs /usr/local/bin/quest1-freedreno-run so any OpenGL / GLES app (X11, Wayland, or
# offscreen) can run on the Adreno 540 GPU via /opt/quest1-freedreno without modifying
# SteamVR, Monado, or Meta's Vulkan stack. Steam (steam-q1) and Desktop mode (steamos-nested-desktop) start through it:
# all that Steam starts has it, its games in their containers too, but SteamVR's programs (src/memtrim/quest1_glchoice.h,
# which also lets one game's launch options say no).
# Run as root: sh holo-freedreno.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }

if [ ! -e /opt/quest1-freedreno/lib/dri/kgsl_dri.so ]; then
	echo "holo-freedreno: /opt/quest1-freedreno missing (tools/build-native.sh)" >&2
fi
# Never register /opt/quest1-freedreno globally in /etc/ld.so.conf.d: quest1-frame-dashboard
# (vrwebhelper) stalled for 38 s and hid the SteamVR dashboard when it loaded Freedreno
# globally (docs/freedreno-kgsl.md, 2026-12-27).
if [ -f /etc/ld.so.conf.d/00-quest1-freedreno.conf ]; then
	rm -f /etc/ld.so.conf.d/00-quest1-freedreno.conf
	ldconfig
fi

cat > /usr/local/bin/quest1-freedreno-run.new <<'EOF'
#!/bin/sh
# quest1-freedreno-run PROGRAM [ARGS]: with Quest 1's Freedreno-on-KGSL Mesa (FD540) for OpenGL / GLES. Steam (steam-q1) and Desktop
# mode are started with it, and what they start inherits it.
# Set LIBGL_ALWAYS_SOFTWARE=1 or QUEST1_FREEDRENO=0 for stock Mesa llvmpipe: ours has the Adreno's driver alone, so a program
# that wants software, or that may not open the GPU, must not find it. What an earlier quest1-freedreno-run gave is taken out then.
# The path is all it takes: glvnd asks for libEGL_mesa.so.0 and libGLX_mesa.so.0 by name. The path of Mesa's
# EGL description is not exported: a Flatpak started from here would look for it in its sandbox, and find no EGL.
F=/opt/quest1-freedreno
without() ( # LIST PATH: the list without that path
	set -f
	IFS=: r=
	for p in $1; do [ "$p" = "$2" ] || r="$r${r:+:}$p"; done
	printf %s "$r"
)
libs=$(without "$LD_LIBRARY_PATH" $F/lib)
# Steam's container for a game: its start script (pressure-vessel-unruntime) drops LD_LIBRARY_PATH and looks for the
# system's OpenGL with SYSTEM_LD_LIBRARY_PATH; /opt is not shown in it unless asked
system=$(without "$SYSTEM_LD_LIBRARY_PATH" $F/lib)
shown=$(without "$PRESSURE_VESSEL_FILESYSTEMS_RO" $F)
case "${LIBGL_ALWAYS_SOFTWARE:-0}" in 0 | n | no | f | false) ;; *) QUEST1_FREEDRENO=0 ;; esac
if [ "${QUEST1_FREEDRENO:-1}" != 0 ] && [ -e $F/lib/libEGL_mesa.so.0 ] && [ -w /dev/kgsl-3d0 ]; then
	# last: the Vulkan shim's folder comes first in Steam's, and nothing before ours has these two names
	libs="$libs${libs:+:}$F/lib" system="$system${system:+:}$F/lib" shown="$shown${shown:+:}$F"
fi
export LD_LIBRARY_PATH="$libs" SYSTEM_LD_LIBRARY_PATH="$system" PRESSURE_VESSEL_FILESYSTEMS_RO="$shown"
[ -n "$libs" ] || unset LD_LIBRARY_PATH
[ -n "$system" ] || unset SYSTEM_LD_LIBRARY_PATH
[ -n "$shown" ] || unset PRESSURE_VESSEL_FILESYSTEMS_RO
exec "$@"
EOF
chmod 755 /usr/local/bin/quest1-freedreno-run.new
mv -f /usr/local/bin/quest1-freedreno-run.new /usr/local/bin/quest1-freedreno-run
