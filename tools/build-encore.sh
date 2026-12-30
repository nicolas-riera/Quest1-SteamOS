#!/bin/bash
# build-encore.sh deps | build OUT [WORK]: Encore's engine (encore-engine, encore-cli: src/questgames) for the headset, on an arm64
# Ubuntu 22.04: its glibc (2.35) is older than Holo's, so what is linked here starts there. encore-app is made by build-native.sh.
#   deps    the tools, as root: clang 22 from apt.llvm.org, the arm64 libraries' headers, CMake at a pinned version
#   build   the two programs into OUT. Downloads (checked) and the tree go into WORK (default /var/tmp/encore)
# On an x86_64 PC: docs/quest-games.md, "Building".
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd)
LLVM=22
# Ubuntu 22.04's CMake is 3.22
CMAKE=4.4.3 CMAKE_SHA256=2efc974dbd63b4444c0e8494b92f2e80c2d7e635b4b80eac2916985ddd8f72a6
case "${1:-}" in
deps)
	. /etc/os-release
	[ "$(uname -m) $ID $VERSION_ID" = "aarch64 ubuntu 22.04" ] || { echo "build-encore: needs Ubuntu 22.04 on arm64" >&2; exit 1; }
	export DEBIAN_FRONTEND=noninteractive
	apt-get update -q
	apt-get install -y -q --no-install-recommends ca-certificates curl
	curl -fsSL --retry 6 --retry-delay 20 --retry-all-errors -o /etc/apt/trusted.gpg.d/apt.llvm.org.asc https://apt.llvm.org/llvm-snapshot.gpg.key
	echo "deb https://apt.llvm.org/jammy/ llvm-toolchain-jammy-$LLVM main" > /etc/apt/sources.list.d/llvm.list
	apt-get update -q
	# SDL takes what it finds: without PipeWire's and PulseAudio's headers it is built silent (build.sh looks)
	apt-get install -y -q --no-install-recommends clang-$LLVM lld-$LLVM llvm-$LLVM libc++-$LLVM-dev libc++abi-$LLVM-dev \
		ninja-build make git patch rsync xz-utils python3 pkg-config glslang-tools libssl-dev zlib1g-dev uuid-dev \
		libpulse-dev libpipewire-0.3-dev libspa-0.2-dev libasound2-dev libdbus-1-dev libudev-dev libusb-1.0-0-dev libsecret-1-dev \
		libx11-dev libxext-dev libxkbcommon-dev libwayland-dev libegl-dev libgl-dev libgbm-dev libdrm-dev
	curl -fsSL --retry 6 --retry-delay 20 --retry-all-errors -o /tmp/cmake.tar.gz \
		"https://github.com/Kitware/CMake/releases/download/v$CMAKE/cmake-$CMAKE-linux-aarch64.tar.gz"
	echo "$CMAKE_SHA256  /tmp/cmake.tar.gz" | sha256sum -c --quiet
	rm -rf /opt/cmake; mkdir -p /opt/cmake
	tar -xzf /tmp/cmake.tar.gz -C /opt/cmake --strip-components=1
	rm /tmp/cmake.tar.gz
	;;
build)
	OUT=$(realpath -m "$2") W=$(realpath -m "${3:-/var/tmp/encore}")
	export PATH=/usr/lib/llvm-$LLVM/bin:/opt/cmake/bin:$PATH
	# cross.cmake on arm64 too: the same flags, whichever machine builds it
	TOOLCHAIN=$R/src/questgames/cross.cmake JOBS=${JOBS:-$(nproc)} bash "$R/src/questgames/build.sh" "$W/src" "$W/work" "$OUT"
	for b in encore-engine encore-cli; do
		readelf -h "$OUT/$b" | grep -q AArch64 || { echo "build-encore: $b is not for arm64" >&2; exit 1; }
		# linked in: the headset's system has no libc++
		! readelf -d "$OUT/$b" | grep -E 'NEEDED.*libc\+\+' || { echo "build-encore: $b needs libc++" >&2; exit 1; }
	done
	ls -l "$OUT"
	;;
*) sed -n 2,7p "$0" | sed 's/^# //' >&2; exit 2 ;;
esac
