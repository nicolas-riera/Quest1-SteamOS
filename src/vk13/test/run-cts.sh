#!/bin/bash
# Khronos' conformance tests (dEQP-VK) over the vulkan13 layer on Mesa's lavapipe cut down to the headset's driver (hide11).
#
#   run-cts.sh build            fetch and build them, only the groups this layer is about (2 cores: ~40 min, 5 GB in $WORK)
#   run-cts.sh cases STEP       write $WORK/cases.txt: every STEPth case of those groups (1: ~110,000)
#   run-cts.sh run [ext|1.3]    run them; $WORK/results-<mode>.txt has one line per case, the summary is printed
#   run-cts.sh mesa             the cases that failed, on Mesa alone: what fails there too is not ours
#
# LAYERS is what `ARCH=native build.sh` made. A crash ends dEQP: it goes on after the case that crashed.
set -eu
WORK=${WORK:-/tmp/quest1-vk13}
LAYERS=${LAYERS:-$WORK/out}
JOBS=${JOBS:-2}
RUN=${RUN:-nice -n 19}
TAG=vulkan-cts-1.3.10.0
CTS=$WORK/cts
BIN=$WORK/build-cts/external/vulkancts/modules/vulkan
export VK_DRIVER_FILES=${VK_DRIVER_FILES:-/usr/share/vulkan/icd.d/lvp_icd.json} LP_NUM_THREADS=1 NODEVICE_SELECT=1 QUEST1_VK13_QUIET=1
unset DISPLAY WAYLAND_DISPLAY # Mesa's device selection layer asks X at each instance, slowly

build() {
	[ -d "$CTS" ] || git clone -q --depth 1 -b $TAG https://github.com/KhronosGroup/VK-GL-CTS "$CTS"
	(cd "$CTS" && python3 external/fetch_sources.py)
	cd "$CTS/external/vulkancts/modules/vulkan"
	git checkout -q CMakeLists.txt vktTestPackage.cpp
	python3 - <<'P'
import re
groups = {'info', 'renderpass', 'renderpass2', 'dynamic_rendering', 'synchronization', 'synchronization2',
          'imageless_framebuffer', 'query_pool', 'api'}
s = open('vktTestPackage.cpp').read()
s = re.sub(r'^    addRootChild\("(\w+)"', lambda m: m.group(0) if m.group(1) in groups else '    //' + m.group(0).strip(), s, flags=re.M)
i = s.index('void createGlslTests')
b, e = s.index('{', i), s.index('\n}', i)
open('vktTestPackage.cpp', 'w').write(s[:b + 1] + '(void)glslTests;' + s[e:])
libs = ['api', 'query-pool', 'synchronization', 'render-pass', 'imageless-framebuffer', 'draw', 'amber']
c = open('CMakeLists.txt').read()
c = re.sub(r'^\tdeqp-vk-([\w-]+)\n', lambda m: m.group(0) if m.group(1) in libs else '', c, flags=re.M)
# what the kept groups take from the ones left out
extra = '''add_library(deqp-vk-extra STATIC image/vktImageLoadStoreUtil.cpp image/vktImageTestsUtil.cpp image/vktImageTexture.cpp
	pipeline/vktPipelineImageUtil.cpp wsi/vktNativeObjectsUtil.cpp ycbcr/vktYCbCrUtil.cpp)
target_include_directories(deqp-vk-extra PRIVATE . util image pipeline wsi ycbcr ${DEQP_INL_DIR})
target_link_libraries(deqp-vk-extra referencerenderer tcutil vkutil)
foreach(m render-pass draw api synchronization query-pool imageless-framebuffer)
	set_property(TARGET deqp-vk-${m} APPEND PROPERTY LINK_LIBRARIES deqp-vk-extra referencerenderer)
	set_property(TARGET deqp-vk-${m} APPEND PROPERTY INTERFACE_LINK_LIBRARIES deqp-vk-extra referencerenderer)
endforeach()
'''
c = c.replace('set(DEQP_VK_LIBS\n', extra + 'set(DEQP_VK_LIBS\n\tdeqp-vk-extra\n\treferencerenderer\n', 1)
open('CMakeLists.txt', 'w').write(c)
P
	$RUN cmake -S "$CTS" -B "$WORK/build-cts" -G Ninja -DCMAKE_BUILD_TYPE=Release -DDEQP_TARGET=vulkan_headless \
		-DSELECTED_BUILD_TARGETS=deqp-vk -DCMAKE_CXX_FLAGS="-w -O1" > "$WORK/cts-cmake.log"
	$RUN ninja -C "$WORK/build-cts" -j "$JOBS" deqp-vk | tail -1
}

cases() { # what no layer can change (geometry shaders, several processes, extensions after 1.3) is left out
	cd "$CTS/external/vulkancts/mustpass/main/vk-default"
	cat dynamic-rendering.txt synchronization.txt synchronization2.txt imageless-framebuffer.txt query-pool.txt \
		renderpass.txt renderpass2.txt api.txt |
		grep -v 'pipeline_library\|fragment_density\|local_read\|geom\|tess\|unused_attachments\|cross_inst\|shared_\|win32' |
		grep -v 'query_pool.statistics\|sparse\|depth_stencil_resolve\|image_clearing\|copy_and_blit.[cdms]\(ore\|edic\|ulti\|parse\)' |
		grep -v 'create_device_unsupported_features.core' | awk -v n="$1" 'NR % n == 0' > "$WORK/cases.txt"
	wc -l "$WORK/cases.txt"
}

go() { # name, case list
	local T try rc=1
	T=$(mktemp -d)
	cp "$2" "$T/todo"
	: > "$WORK/results-$1.txt"
	cd "$T"
	for try in $(seq 1 100); do
		[ -s todo ] || break
		rc=0
		$RUN "$BIN/deqp-vk" --deqp-archive-dir="$BIN" --deqp-caselist-file=todo --deqp-log-images=disable \
			--deqp-log-shader-sources=disable --deqp-log-filename=log.qpa --deqp-watchdog=enable > out 2>&1 || rc=$?
		awk -v q="'" '/^Test case /{t=$3; gsub(q, "", t); sub(/\.\.$/, "", t)}
			t && /^  [A-Z][A-Za-z]* \(/{r=$1; $1=""; print t "\t" r "\t" $0; t=""}
			END{if (t) print t "\tCRASH\t"}' out > new
		[ -s new ] || { tail -3 out; break; }
		grep -h '^hide11: LEAK' out || true
		cat new >> "$WORK/results-$1.txt"
		cut -f1 "$WORK/results-$1.txt" > done
		grep -vxFf done "$2" > todo || true
	done
	rm -rf "$T"
	cut -f2 "$WORK/results-$1.txt" | sort | uniq -c
	grep -v -P '\t(Pass|NotSupported)\t' "$WORK/results-$1.txt" || true
}

case ${1:-} in
build) build ;;
cases) cases "${2:-10}" ;;
run)
	export QUEST1_VK13=${2:-ext} VK_LAYER_PATH=$LAYERS VK_INSTANCE_LAYERS=VK_LAYER_QUEST1_vulkan13:VK_LAYER_QUEST1_hide11
	go "$QUEST1_VK13" "$WORK/cases.txt"
	;;
mesa)
	cat "$WORK"/results-ext.txt "$WORK"/results-1.3.txt 2> /dev/null | grep -v -P '\t(Pass|NotSupported)\t' | cut -f1 | sort -u > "$WORK/failed.txt"
	go mesa "$WORK/failed.txt"
	;;
*) sed -n '2,11s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
