#!/bin/bash
# build.sh OUT: q1clr.exe, for arm64 Windows (docs/pc-games.md, "XNA games without FEX"). Needs clang, lld, llvm-dlltool and mingw-w64's headers; no mingw for
# arm64: the few functions it calls are imported by the names below.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd) OUT=$(realpath -m "$1") W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
mkdir -p "$OUT"
DLLTOOL=$(command -v llvm-dlltool || ls /usr/bin/llvm-dlltool-* | tail -1)
lib() {
	name=$1; shift
	printf 'LIBRARY %s.dll\nEXPORTS\n' "$name" > "$W/$name.def"
	printf '%s\n' "$@" >> "$W/$name.def"
	"$DLLTOOL" -m arm64 -d "$W/$name.def" -l "$W/lib$name.a"
}
lib kernel32 GetProcAddress GetModuleHandleW GetModuleFileNameW ExitProcess HeapAlloc GetProcessHeap WideCharToMultiByte lstrlenW lstrlenA lstrcpyW lstrcatW \
	GetEnvironmentVariableW FindFirstFileW FindNextFileW FindClose GetFullPathNameW GetCommandLineW VirtualAlloc FlushInstructionCache GetCurrentProcess
lib user32 SetWindowLongPtrW SetWindowLongW
lib shell32 CommandLineToArgvW
lib mscoree CLRCreateInstance
for h in ${MINGW_INCLUDE:-/usr/share/mingw-w64/include /usr/x86_64-w64-mingw32/include}; do [ ! -d "$h" ] || INC+=(-isystem "$h"); done
clang --target=aarch64-w64-mingw32 -O2 -Wall -Wno-ignored-attributes -Wno-pragma-pack -Wno-deprecated-non-prototype "${INC[@]}" -fno-builtin -nostdlib \
	-fuse-ld=lld -Wl,-e,start -Wl,--subsystem,windows -o "$OUT/q1clr.exe" "$HERE/q1clr.c" -L"$W" -lkernel32 -luser32 -lshell32 -lmscoree
