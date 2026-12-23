#!/bin/sh
# What app/build.sh needs beside what GitHub's machines have (Rust, Python): the assembler of the film decoder, on Linux the
# fonts' library and a virtual screen, on macOS the Intel target (the machine is Apple silicon).
set -e
case "$(uname -s)" in
Linux)
	sudo apt-get update -q >/dev/null
	sudo apt-get install -y -q nasm libfontconfig1-dev pkg-config xvfb libgl1-mesa-dri libxkbcommon-x11-0 >/dev/null
	;;
Darwin)
	# (2026-12-23: a machine could not resolve Homebrew's host for three minutes, and the whole job failed)
	n=0
	until brew install --quiet nasm; do
		n=$((n + 1))
		[ $n -lt 5 ] || exit 1
		sleep 60
	done
	rustup target add aarch64-apple-darwin x86_64-apple-darwin
	;;
*)
	curl -fsSL --retry 5 -o nasm.zip https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/win64/nasm-2.16.03-win64.zip
	echo "3ee4782247bcb874378d02f7eab4e294a84d3d15f3f6ee2de2f47a46aa7226e6  nasm.zip" | sha256sum -c -
	mkdir -p "$RUNNER_TEMP/nasm" && unzip -q -j nasm.zip -d "$RUNNER_TEMP/nasm" && rm nasm.zip
	cygpath -w "$RUNNER_TEMP/nasm" >> "$GITHUB_PATH"
	;;
esac
nasm -v 2>/dev/null || true
