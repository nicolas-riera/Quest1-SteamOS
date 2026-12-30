#!/bin/bash
# make.sh WINE_MONO OUT: a small XNA 4 game of our own, made as such games are (x86, against Microsoft's names, with an x86 native library), to try an arm64
# Mono with (docs/pc-games.md, "XNA games without FEX"). WINE_MONO: the unpacked folder of a release of Wine-Mono; only the public key of its
# Microsoft.Xna.Framework is read, for the references to have the name that a game's have.
# Needs mcs (Debian: mono-mcs), clang, lld, i686-w64-mingw32-gcc.
#
#   wine OUT/game/Demo.exe                                     as Wine starts it: x86 Mono, under FEX on arm64
#   Q1CLR_LIBRARIES='Z:\...\OUT\arm64' wine q1clr.exe 'Z:\...\OUT\game\Demo.exe'         arm64 Mono
#   ... Demo.exe bench 60                                      the game's kind of work, milliseconds for a round
#
# It writes log.txt and shot.png beside Demo.exe, draws 30 pictures and ends with status 7.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd) MONO=$(realpath "$1") OUT=$(realpath -m "$2")
mkdir -p "$OUT/ref" "$OUT/game/Content/sub" "$OUT/arm64"
cd "$HERE"
python3 -I - "$HERE/../../../../tools/headset-dev" "$MONO"/lib/mono/gac/Microsoft.Xna.Framework/*/Microsoft.Xna.Framework.dll "$OUT/ref/xna.pub" <<'P'
import sys
sys.path.insert(0, sys.argv[1])
sys.dont_write_bytecode = True
import dotnet_scan
with open(sys.argv[2], "rb") as f, open(sys.argv[3], "wb") as out:
    out.write(dotnet_scan.Image(f.read()).public_key()[1])
P
KEY=(-delaysign+ "-keyfile:$OUT/ref/xna.pub" -nowarn:0169,0649,0414,1699,0108 -t:library)
X=Microsoft.Xna.Framework
R=()
for part in "" .Graphics .Game; do
	mcs "${KEY[@]}" "${R[@]}" "-out:$OUT/ref/$X$part.dll" "$X$part.cs"
	R+=("-r:$OUT/ref/$X$part.dll")
done
mcs -optimize+ -platform:x86 -t:winexe -nowarn:0649 -r:System.Configuration.dll "${R[@]}" "-out:$OUT/game/Demo.exe" game.cs bench.cs
echo '<?xml version="1.0"?><configuration><appSettings><add key="q" value="from Demo.exe.config"/></appSettings></configuration>' > "$OUT/game/Demo.exe.config"
python3 -I mkxnb.py "$OUT/game/Content/sub/brick.xnb"
i686-w64-mingw32-gcc -O2 -nostdlib -shared -Wl,-e,_DllMainCRTStartup@12 -o "$OUT/game/q1demo.dll" q1demo.c
clang --target=aarch64-w64-mingw32 -O2 -nostdlib -shared -fuse-ld=lld -Wl,-e,DllMainCRTStartup -o "$OUT/arm64/q1demo.dll" q1demo.c
