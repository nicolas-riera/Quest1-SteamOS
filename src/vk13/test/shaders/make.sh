#!/bin/sh
# Compiles the test's shaders into ../vk13test_spv.h (glslangValidator, spirv-val from spirv-tools).
# For Vulkan 1.3, so in SPIR-V 1.6: the layer has to bring them down. The probes of hidden extensions: for 1.1.
set -e
cd "$(dirname "$0")"
OUT=../vk13test_spv.h
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
echo "// Made by shaders/make.sh from the files next to it." > "$OUT"
one() { # file, name, target
	glslangValidator -V --target-env "$3" --quiet -o "$T/s.spv" "$1"
	spirv-val --target-env "$3" --scalar-block-layout "$T/s.spv"
	printf 'static const unsigned %s_spv[] = {\n' "$2" >> "$OUT"
	od -An -v -tx4 "$T/s.spv" | sed 's/^ *//; s/ /,0x/g; s/^/\t0x/; s/$/,/' >> "$OUT"
	echo "};" >> "$OUT"
}
one tri.vert tri_vert vulkan1.3
one color.frag color_frag vulkan1.3
one terminate.frag terminate_frag vulkan1.3
one later.comp later_comp vulkan1.3
one sample1.comp sample1_comp vulkan1.3
one demote.frag demote_frag vulkan1.1
one demote.frag demote16_frag vulkan1.3
one address.comp address_comp vulkan1.1
one indexing.comp indexing_comp vulkan1.1
one scalar.comp scalar_comp vulkan1.1
one small.comp small_comp vulkan1.1
