#!/bin/sh
# Builds the vulkan13 layer, Khronos' synchronization2 layer and the test program into $OUT (default: ./out).
#
#   build.sh              for the headset (WSL Debian: g++-aarch64-linux-gnu, cmake, ninja, git, network the first time)
#   ARCH=native build.sh  for this PC, with the test layer that imitates the headset's driver (tests/test_vk13.py)
#   ... layer             without Khronos' part: no download, no cmake, headers from $VULKAN_HEADERS
#
# Khronos' layer is not in the repository: its sources are fetched at the tag below and built unchanged (Apache-2.0, its
# licence goes next to the library).
set -e
cd "$(dirname "$0")"
HERE=$PWD
OUT=${OUT:-$HERE/out}
WORK=${WORK:-/tmp/quest1-vk13}
ARCH=${ARCH:-aarch64}
TAG=vulkan-sdk-1.4.363.0
RUN=${RUN:-} # e.g. "nice -n 19 taskset -c 14,15"
JOBS=${JOBS:-2}
mkdir -p "$OUT" "$WORK"

if [ "$ARCH" = native ]; then
	CC=${CC:-gcc} TOOLCHAIN=
else
	CC=${CC:-aarch64-linux-gnu-gcc}
	TOOLCHAIN="-DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc
		-DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++"
fi

if [ "$1" = layer ]; then
	HEADERS=${VULKAN_HEADERS:-/root/Vulkan-Headers/include}
else
	HEADERS=$WORK/prefix-$ARCH/include
	for r in Vulkan-Headers Vulkan-Utility-Libraries Vulkan-ExtensionLayer; do
		[ -d "$WORK/$r" ] || git clone -q --depth 1 -b $TAG "https://github.com/KhronosGroup/$r" "$WORK/$r"
	done
	for r in Vulkan-Headers Vulkan-Utility-Libraries Vulkan-ExtensionLayer; do
		B=$WORK/build-$ARCH-$r
		# shellcheck disable=SC2086 # the options are words
		$RUN cmake -S "$WORK/$r" -B "$B" -G Ninja $TOOLCHAIN -DCMAKE_BUILD_TYPE=MinSizeRel -DBUILD_TESTS=OFF \
			-DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_WSI_WAYLAND_SUPPORT=OFF -DBUILD_WSI_XCB_SUPPORT=OFF \
			-DBUILD_WSI_XLIB_SUPPORT=OFF -DCMAKE_INSTALL_PREFIX="$WORK/prefix-$ARCH" \
			-DCMAKE_PREFIX_PATH="$WORK/prefix-$ARCH" -DCMAKE_FIND_ROOT_PATH="$WORK/prefix-$ARCH" \
			-DCMAKE_SHARED_LINKER_FLAGS="-static-libstdc++ -static-libgcc" \
			-DCMAKE_MODULE_LINKER_FLAGS="-static-libstdc++ -static-libgcc" > "$WORK/cmake.log" 2>&1 ||
			{ cat "$WORK/cmake.log"; exit 1; }
		if [ $r = Vulkan-ExtensionLayer ]; then
			$RUN ninja -C "$B" -j "$JOBS" VkLayer_khronos_synchronization2 | tail -1
			cp "$B/layers/libVkLayer_khronos_synchronization2.so" "$OUT/"
			cp "$WORK/$r/LICENSES/Apache-2.0.txt" "$OUT/libVkLayer_khronos_synchronization2.LICENSE.txt"
		else
			$RUN ninja -C "$B" -j "$JOBS" install | tail -1
		fi
	done
fi

FLAGS="-std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -I$HEADERS"
# shellcheck disable=SC2086 # the flags are words
{
	$RUN $CC $FLAGS -fPIC -shared -fvisibility=hidden -o "$OUT/libVkLayer_quest1_vulkan13.so" vk13.c -ldl -lpthread
	$RUN $CC $FLAGS -o "$OUT/vk13test" test/vk13test.c -ldl -lpthread
	[ "$ARCH" != native ] || $RUN $CC $FLAGS -fPIC -shared -fvisibility=hidden -o "$OUT/libVkLayer_quest1_hide11.so" test/hide11.c
}
cp VkLayer_quest1_vulkan13.json q1vk13 test/probe.sh "$OUT/"
[ "$ARCH" != native ] || cp test/VkLayer_quest1_hide11.json "$OUT/"
ls -la "$OUT"
