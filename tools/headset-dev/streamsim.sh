#!/bin/sh
# Cross-build streamsim.cpp (WSL Debian, g++-aarch64-linux-gnu, OpenVR SDK in /root/openvr-sdk) as "vrlink": the name
# the layer and the shim act for. Install it on the headset outside Steam's tree, e.g. /home/steamos/q1sim/vrlink.
set -e
cd "$(dirname "$0")"
aarch64-linux-gnu-g++ -std=c++17 -O2 -Wall -I/root/openvr-sdk/headers -o vrlink streamsim.cpp \
	-L/opt/q1libs -l:libopenvr_api.so -Wl,-rpath,/opt/steamvr/bin/linuxarm64 -Wl,--allow-shlib-undefined
ls -la vrlink
