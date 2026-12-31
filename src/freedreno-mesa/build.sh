#!/bin/sh
# Build Mesa 25.2.7 with the Quest 1 Freedreno KGSL backend into /opt/quest1-freedreno
# (or DESTDIR=$DESTDIR / PREFIX=$PREFIX). Keeps Meta's Vulkan stack completely untouched.
# Usage: sh build.sh [work_dir]
set -e
D=$(cd "$(dirname "$0")" && pwd)
W=${1:-/var/tmp/q1-freedreno-build}
PREFIX=${PREFIX:-/opt/quest1-freedreno}
JOBS=${JOBS:-$(nproc)}
MESA_VER=25.2.7
MESA_URL=https://archive.mesa3d.org/mesa-$MESA_VER.tar.xz
MESA_SHA256=b40232a642011820211aab5a9cdf754e106b0bce15044bc4496b0ac9615892ad

mkdir -p "$W"
TAR="$W/mesa-$MESA_VER.tar.xz"
if [ ! -f "$TAR" ]; then
	curl -fsSL --retry 6 --retry-delay 20 --retry-all-errors -o "$TAR" "$MESA_URL"
fi
echo "$MESA_SHA256  $TAR" | sha256sum -c --quiet

SRC="$W/mesa-$MESA_VER"
rm -rf "$SRC"
tar -xf "$TAR" -C "$W"
cd "$SRC"
patch -p1 < "$D/quest1-mesa-kgsl.patch"

meson setup build \
	--prefix="$PREFIX" \
	-Dbuildtype=release \
	-Dgallium-drivers=freedreno \
	-Dfreedreno-kmds=kgsl \
	-Dvulkan-drivers= \
	-Dplatforms=x11,wayland \
	-Dglx=dri \
	-Degl=enabled \
	-Dgles1=disabled \
	-Dgles2=enabled \
	-Dgbm=enabled \
	-Dllvm=disabled \
	-Dglvnd=enabled \
	-Dvideo-codecs= \
	-Dgallium-va=disabled \
	-Dgallium-vdpau=disabled \
	-Dintel-rt=disabled \
	-Dandroid-libbacktrace=disabled

ninja -C build -j"$JOBS"
DESTDIR="${DESTDIR:-}" ninja -C build install
ln -sf libdril_dri.so "${DESTDIR:-}$PREFIX/lib/dri/swrast_dri.so"
echo "installed Freedreno KGSL Mesa into ${DESTDIR:-}$PREFIX"
