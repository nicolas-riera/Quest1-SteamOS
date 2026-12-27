#!/bin/sh
# Freedreno (FD540) OpenGL / GLES over KGSL (/dev/kgsl-3d0): docs/freedreno-kgsl.md.
#
# Installs /usr/local/bin/quest1-freedreno-run so any OpenGL / GLES app (X11, Wayland, or
# offscreen) can run on the Adreno 540 GPU via /opt/quest1-freedreno without modifying
# SteamVR, Monado, or Meta's Vulkan stack. steamos-nested-desktop uses /opt/quest1-freedreno
# automatically unless QUEST1_FREEDRENO=0 or LIBGL_ALWAYS_SOFTWARE=1 is set.
# Run as root: sh holo-freedreno.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }

if [ ! -e /opt/quest1-freedreno/lib/dri/kgsl_dri.so ]; then
	echo "holo-freedreno: /opt/quest1-freedreno missing (tools/build-native.sh)" >&2
else
	# Register ahead of /usr/lib so Steam's pressure-vessel container imports Freedreno
	# (libGLX_mesa / libEGL_mesa / libgallium / dri) instead of stock Mesa llvmpipe.
	echo /opt/quest1-freedreno/lib > /etc/ld.so.conf.d/00-quest1-freedreno.conf
	ldconfig
fi

cat > /usr/local/bin/quest1-freedreno-run.new <<'EOF'
#!/bin/sh
# Run a command with Quest 1's Freedreno-on-KGSL Mesa (FD540) for OpenGL / GLES.
# Set LIBGL_ALWAYS_SOFTWARE=1 or QUEST1_FREEDRENO=0 to fall back to stock Mesa llvmpipe.
if [ "${QUEST1_FREEDRENO:-1}" != 0 ] && [ -d /opt/quest1-freedreno/lib/dri ]; then
	export LD_LIBRARY_PATH="/opt/quest1-freedreno/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
	export LIBGL_DRIVERS_PATH=/opt/quest1-freedreno/lib/dri
	export __EGL_VENDOR_LIBRARY_FILENAMES=/opt/quest1-freedreno/share/glvnd/egl_vendor.d/50_mesa.json
fi
exec "$@"
EOF
chmod 755 /usr/local/bin/quest1-freedreno-run.new
mv -f /usr/local/bin/quest1-freedreno-run.new /usr/local/bin/quest1-freedreno-run
