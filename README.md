# Prebuilt binaries

Built from commit 481827c2c40698ad7cc4db940f1f5a28fde08712 of the main branch by `tools/build-native.sh` (native-arm64.tar.zst) and
`tools/build-boot.sh` (boot-native-holo.img, installer.img). The installer downloads them and checks them against
`manifest.json`. This branch is replaced by each new build (`tools/publish-prebuilt.sh`).
