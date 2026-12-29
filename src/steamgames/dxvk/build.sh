#!/bin/bash
# build.sh SOURCE OUT: DXVK-Sarek with quest1.patch, for the PC games that Steam starts (docs/pc-games.md). Direct3D 8 to 11 on Vulkan 1.1.
# SOURCE: its tree at SAREK_COMMIT (tools/build-native.sh fetches it). OUT: aarch64-windows/ and i386-windows/, named as in Proton's own
# files/lib/wine/dxvk. The first holds x86-64 libraries: they run inside the game, on FEX, and Wine takes them like Arm64EC ones.
# Needs mingw-w64 (gcc), meson, ninja, glslang, and the Vulkan and SPIR-V headers of the build system.
set -euo pipefail
SRC=$(cd "$1" && pwd) OUT=$(realpath -m "$2") HERE=$(cd "$(dirname "$0")" && pwd)
cd "$SRC"
patch -p1 --forward < "$HERE/quest1.patch"
# mingw does not look into /usr/include, and meson.build takes these two when they are there
mkdir -p include/vulkan/include include/spirv/include
cp -r /usr/include/vulkan /usr/include/vk_video include/vulkan/include/
cp -r /usr/include/spirv include/spirv/include/
for bits in 64 32; do
	cpu=x86_64 name=aarch64-windows
	[ $bits = 32 ] && cpu=i686 name=i386-windows
	meson setup --cross-file build-win$bits.txt --buildtype release -Denable_ddraw=false "build.$bits"
	ninja -j "${JOBS:-$(nproc)}" -C "build.$bits"
	mkdir -p "$OUT/$name"
	for d in d3d8 d3d9 d3d10core d3d11 dxgi; do
		$cpu-w64-mingw32-strip -o "$OUT/$name/$d.dll" "$(find "build.$bits/src" -name $d.dll)"
		# only what Windows itself has: a library of mingw's is not in the game's folder
		! $cpu-w64-mingw32-objdump -p "$OUT/$name/$d.dll" | grep -iE 'DLL Name: (lib|mingw)' || exit 1
	done
done
install -m644 LICENSE "$OUT/LICENSE"
