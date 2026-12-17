#!/bin/sh
# roomview_warp.{vert,frag}, roomview_warp_depth.frag, roomview_side* -> roomview_warp_spv.h (roomview_gpu.h). Needs glslangValidator (Debian: glslang-tools). The
# header is committed: the headset's build needs no shader compiler.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d)
glslangValidator -V --vn roomview_warp_vert -o "$T/vert.h" roomview_warp.vert >/dev/null
glslangValidator -V --vn roomview_warp_frag -o "$T/frag.h" roomview_warp.frag >/dev/null
glslangValidator -V --vn roomview_warp_depth_frag -o "$T/none.h" roomview_warp_depth.frag >/dev/null
glslangValidator -V --vn roomview_side_vert -o "$T/side.h" roomview_side.vert >/dev/null
glslangValidator -V --vn roomview_side_match_frag -o "$T/match.h" roomview_side_match.frag >/dev/null
glslangValidator -V --vn roomview_side_vote_frag -o "$T/vote.h" roomview_side_vote.frag >/dev/null
{
	echo "// Made by build_warp_shaders.sh from roomview_warp*.vert and .frag: do not edit."
	echo "#pragma once"
	echo "#include <stdint.h>"
	cat "$T/vert.h" "$T/frag.h" "$T/none.h" "$T/side.h" "$T/match.h" "$T/vote.h" | tr -d '\r' | grep -v '^[[:space:]]*//\|^[[:space:]]*$\|pragma' | sed 's/^const uint32_t/static const uint32_t/'
} > roomview_warp_spv.h
rm -r "$T"
