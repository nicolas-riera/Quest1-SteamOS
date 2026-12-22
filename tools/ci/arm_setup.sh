#!/bin/sh
# arm_setup.sh FOLDER [PACKAGE...]: full-image.yml's jobs on GitHub's arm64 runner: room on the disk, the tools, the work folder
set -e
Q1=$1; shift
sudo rm -rf /usr/share/dotnet /usr/local/lib/android /opt/ghc /opt/hostedtoolcache/CodeQL
sudo apt-get update
# update.py: GNU tar, zstd and libzstd, e2fsprogs (mkfs.ext4 that knows orphan_file); image_tests.py: readelf (binutils),
# systemd-nspawn and machinectl (systemd-container)
sudo apt-get install -y --no-install-recommends zstd libzstd1 e2fsprogs tar binutils systemd-container jq "$@"
mkfs.ext4 -V
sudo mkdir -p "$Q1" && sudo chown "$(id -u):$(id -g)" "$Q1"
uname -a; nproc; free -h; df -h /
