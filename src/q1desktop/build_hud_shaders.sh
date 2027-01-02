#!/bin/sh
# hud_over.{vert,frag} -> hud_over_spv.h (hud_over.h). Needs glslangValidator (Debian: glslang-tools). The header is committed: the headset's
# build needs no shader compiler.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d)
glslangValidator -V --vn hud_over_vert -o "$T/vert.h" hud_over.vert >/dev/null
glslangValidator -V --vn hud_over_frag -o "$T/frag.h" hud_over.frag >/dev/null
{
	echo "// Made by build_hud_shaders.sh from hud_over.vert and .frag: do not edit."
	echo "#pragma once"
	echo "#include <stdint.h>"
	cat "$T/vert.h" "$T/frag.h" | tr -d '\r' | grep -v '^[[:space:]]*//\|^[[:space:]]*$\|pragma' | sed 's/^const uint32_t/static const uint32_t/'
} > hud_over_spv.h
rm -r "$T"
