# Prebuilt binaries

Built from commit cfb7ece073f1013318aae6420c822705dd905289 of the main branch by `tools/build-native.sh` (native-arm64.tar.zst) and
`tools/build-boot.sh` (boot-native-holo.img, installer.img). The installer downloads them and checks them against
`manifest.json`. This branch is replaced by each new build (`tools/publish-prebuilt.sh`).
