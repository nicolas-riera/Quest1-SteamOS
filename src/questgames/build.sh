#!/bin/bash
# build.sh SOURCES WORK OUT: the engine of Encore, for arm64 (docs/quest-games.md). Venture's source at the commit in
# `upstream`, less cut.txt, plus patches/ and files/. SOURCES: a folder for the downloads (kept). WORK: the tree and the build.
# OUT: the folder for encore-engine and encore-cli. On arm64 with clang, lld, libc++, cmake, ninja, glslang, python3 and OpenSSL's headers; on another CPU
# with TOOLCHAIN=file (cross.cmake). JOBS: 2 by default.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$(realpath -m "$1") work=$(realpath -m "$2") out=$(realpath -m "$3")
. "$here/upstream"
mkdir -p "$src" "$work" "$out"

fetch() { # name sha256 url
	if ! echo "$2  $src/$1" | sha256sum -c --status 2>/dev/null; then
		curl -fSL --retry 6 --retry-delay 20 --retry-all-errors -o "$src/$1.part" "$3"
		echo "$2  $src/$1.part" | sha256sum -c --quiet
		mv "$src/$1.part" "$src/$1"
	fi
}
fetch "venture-$COMMIT.tar.gz" "$SOURCE_SHA256" "https://codeload.github.com/Villagers654/Venture/tar.gz/$COMMIT"
# headers alone: JNI's, and those of the FFmpeg that Venture's release carries (made by its configure script)
fetch jdk.tar.gz 23e37e026f12f3e706f18938ff611db3032d075b09d0879a25d06718c773e223 \
	"https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.12.1%2B1/OpenJDK21U-jdk_aarch64_linux_hotspot_21.0.12.1_1.tar.gz"
fetch ffmpeg.tar.xz 8155bdaf6640bfcec206d543a152832d1737a225eb64edf7d9e4f912f0f04bac \
	"https://github.com/Villagers654/Venture/releases/download/v$VERSION/Venture-source-ffmpeg-8.1.4.tar.xz"

# the tree: made again only when something it is made of changed, so that a second build compiles little
stamp=$(cd "$here" && find upstream cut.txt patches files -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum)
if [ "$(cat "$work/tree.stamp" 2>/dev/null)" != "$stamp" ]; then
	rm -rf "$work/new"
	mkdir -p "$work/new" "$work/tree"
	tar -xzf "$src/venture-$COMMIT.tar.gz" -C "$work/new" --strip-components=1
	while read -r path; do
		case "$path" in '' | '#'*) continue ;; esac
		# a line that names nothing any more is a cut to look at again, after a new version of Venture
		compgen -G "$work/new/$path" >/dev/null || { echo "build.sh: cut.txt names $path, which is not there" >&2; exit 1; }
		rm -rf "$work/new"/$path
	done <"$here/cut.txt"
	for p in "$here"/patches/*.patch; do
		[ -e "$p" ] || continue
		patch -d "$work/new" -p1 --no-backup-if-mismatch -F0 -s <"$p"
	done
	cp -r "$here/files/." "$work/new/"
	# unchanged files keep their time: cmake rebuilds what differs
	rsync -rlc --delete "$work/new/" "$work/tree/"
	rm -rf "$work/new"
	echo "$stamp" >"$work/tree.stamp"
fi
if [ ! -e "$work/jdk/include/jni.h" ]; then
	mkdir -p "$work/jdk"
	tar -xzf "$src/jdk.tar.gz" -C "$work/jdk" --strip-components=1 --wildcards '*/include'
fi
if [ ! -e "$work/ffmpeg/include/libavutil/avconfig.h" ]; then
	rm -rf "$work/ffmpeg-src" "$work/ffmpeg"
	mkdir -p "$work/ffmpeg-src"
	tar -xJf "$src/ffmpeg.tar.xz" -C "$work/ffmpeg-src" --strip-components=1
	(cd "$work/ffmpeg-src" && ./configure --prefix="$work/ffmpeg" --disable-everything --disable-autodetect --disable-asm \
		--disable-programs --disable-doc --cc=clang >/dev/null && make install-headers >/dev/null)
	rm -rf "$work/ffmpeg-src"
fi

cmake -S "$work/tree" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release ${TOOLCHAIN:+-DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN"} \
	-DENCORE_JDK="$work/jdk" -DENCORE_FFMPEG_INCLUDE="$work/ffmpeg/include" -DFETCHCONTENT_BASE_DIR="$work/deps"
# Through ALSA a game goes silent for good as Steam links its sound anew, a few seconds after its start (headset, 2026-12-24)
for driver in PULSEAUDIO PIPEWIRE; do
	grep -rqs --include=SDL_build_config.h "define SDL_AUDIO_DRIVER_$driver 1" "$work/deps/sdl3-build" || {
		echo "build.sh: SDL was configured without $driver: its headers for arm64 are missing" >&2
		exit 1
	}
done
cmake --build "$work/build" -j "${JOBS:-2}" --target encore-engine encore-cli -- ${NINJAFLAGS:-}
for program in encore-engine encore-cli; do
	"${STRIP:-llvm-strip}" -o "$out/$program.new" "$work/build/bin/$program"
	mv "$out/$program.new" "$out/$program"
done
