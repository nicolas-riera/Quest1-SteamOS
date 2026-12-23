#!/bin/sh
# Cross-build trackedcam_test (WSL Debian, g++-aarch64-linux-gnu, OpenVR SDK in /root/openvr-sdk).
# openvr_api is loaded at run time: LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64
set -e
cd "$(dirname "$0")"
aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers -o trackedcam_test trackedcam_test.cpp \
	-L/opt/q1libs -l:libopenvr_api.so -Wl,-rpath,/opt/steamvr/bin/linuxarm64 -Wl,--allow-shlib-undefined
aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers -o vrmailbox vrmailbox.cpp \
	-L/opt/q1libs -l:libopenvr_api.so -Wl,-rpath,/opt/steamvr/bin/linuxarm64 -Wl,--allow-shlib-undefined
aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers -o vrscene_idle vrscene_idle.cpp \
	-L/opt/q1libs -l:libopenvr_api.so -Wl,-rpath,/opt/steamvr/bin/linuxarm64 -Wl,--allow-shlib-undefined
# depth_test (headset depth from the bottom stereo pair; needs no OpenVR library at run time)
aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers -o depth_test depth_test.cpp ../steamvr-quest1/stereo_depth.cpp
# dense_eval (offline evaluation of the dense stereo; runs anywhere, build natively in WSL for x86 or with the aarch64 compiler)
aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers -o dense_eval dense_eval.cpp ../steamvr-quest1/stereo_dense.cpp ../steamvr-quest1/stereo_depth.cpp
# passthrough_sim (what an eye sees of the passthrough, end to end, on a rendered room): in WSL, x86; its GPU picture needs
# a Vulkan driver (Debian: mesa-vulkan-drivers)
g++ -std=gnu++17 -O2 -fopenmp -I/root/openvr-sdk/headers -I/root/Vulkan-Headers/include -o passthrough_sim passthrough_sim.cpp \
	../steamvr-quest1/stereo_dense.cpp -ldl
# floor_eval (the floor finder on rendered pictures through the real stereo; in WSL, x86; a few minutes)
g++ -std=gnu++17 -O3 -fno-math-errno -fno-trapping-math -I/root/openvr-sdk/headers -o floor_eval floor_eval.cpp \
	../steamvr-quest1/stereo_dense.cpp
