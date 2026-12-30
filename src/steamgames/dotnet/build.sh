#!/bin/bash
# build.sh LSTEAMCLIENT OUT: q1clr.exe and arm64/, the libraries it gives a game, for arm64 Windows (docs/pc-games.md, "XNA games without FEX").
# LSTEAMCLIENT: that folder of Proton's sources (tools/build-native.sh fetches it), for the list of Steam's functions. Without one (""), no steam_api.dll.
# Needs clang, lld, llvm (llvm-dlltool), python and mingw-w64's headers; no mingw for arm64: what is imported is by the names below.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd) STEAM=${1:+$(realpath "$1")} OUT=$(realpath -m "$2") W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
mkdir -p "$OUT/arm64"
DLLTOOL=$(command -v llvm-dlltool || ls /usr/bin/llvm-dlltool-* | tail -1)
LIBS=()
lib() {
	name=$1; shift
	printf 'LIBRARY %s.dll\nEXPORTS\n' "$name" > "$W/$name.def"
	printf '%s\n' "$@" >> "$W/$name.def"
	"$DLLTOOL" -m arm64 -d "$W/$name.def" -l "$W/lib$name.a"
	LIBS+=("-l$name")
}
lib kernel32 GetProcAddress GetModuleHandleW GetModuleFileNameW LoadLibraryW ExitProcess HeapAlloc HeapFree GetProcessHeap WideCharToMultiByte lstrlenW \
	lstrlenA lstrcpyW lstrcatW lstrcmpA lstrcpynA GetEnvironmentVariableW FindFirstFileW FindNextFileW FindClose GetFullPathNameW GetCommandLineW VirtualAlloc \
	VirtualProtect FlushInstructionCache GetCurrentProcess GetProcessTimes GetSystemTimeAsFileTime GetTickCount CreateFileW WriteFile GetFileSizeEx CloseHandle \
	CreateThread Sleep CreateFileMappingW MapViewOfFile GetEnvironmentVariableA IsBadReadPtr GetLastError InitializeCriticalSection EnterCriticalSection LeaveCriticalSection
lib user32 SetWindowLongPtrW SetWindowLongW wsprintfA wvsprintfA wsprintfW
lib shell32 CommandLineToArgvW ShellExecuteW SHFileOperationW
lib advapi32 RegGetValueA
lib mscoree CLRCreateInstance
lib ucrtbase memset memcpy
for h in ${MINGW_INCLUDE:-/usr/share/mingw-w64/include /usr/x86_64-w64-mingw32/include}; do [ ! -d "$h" ] || INC+=(-isystem "$h"); done
make() {
	out=$1; shift
	clang --target=aarch64-w64-mingw32 -O2 -Wall -Wno-ignored-attributes -Wno-pragma-pack -Wno-deprecated-non-prototype -Wno-unknown-pragmas "${INC[@]}" -I"$HERE" \
		-I"$W" -fno-builtin -mno-stack-arg-probe -nostdlib -fuse-ld=lld -s -o "$out" "$@" -L"$W" "${LIBS[@]}"
}
make "$OUT/q1clr.exe" -Wl,-e,start -Wl,--subsystem,windows "$HERE/q1clr.c"
for name in nfd CUESDK_2015 LogitechLedEnginesWrapper ReLogic.Native GNS_wrapper; do
	make "$OUT/arm64/$name.dll" -shared -Wl,-e,DllMainCRTStartup "-DLIB_${name//./_}" "$HERE/stand_ins.c"
done
[ -n "$STEAM" ] || exit 0
python3 -I "$HERE/steam_table.py" "$STEAM" "$W/steam_table"
make "$OUT/arm64/steam_api.dll" -shared -Wl,-e,DllMainCRTStartup "$HERE/steam_api.c" "$HERE/steam_call.S" "$W/steam_table.S"
