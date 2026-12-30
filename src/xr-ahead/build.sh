#!/bin/sh
# Cross-build of the layer (WSL Debian, g++-aarch64-linux-gnu, the OpenXR SDK's headers in /root/OpenXR-SDK). tools/build-native.sh builds it for the image
set -e
cd "$(dirname "$0")"
aarch64-linux-gnu-g++ -std=c++17 -O2 -Wall -fPIC -shared -fvisibility=hidden -I"${XR:-/root/OpenXR-SDK/include}" -o libquest1_xr_ahead.so xr_ahead.cpp
