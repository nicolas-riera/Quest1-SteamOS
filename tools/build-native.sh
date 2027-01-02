#!/bin/bash
# Build every arm64 binary of ours that the headset system runs, from public sources only, into one archive
# (prebuilt/native-arm64.tar.zst) that the installer unpacks over the image (installer/parts.py, step
# "native"). Nothing of Meta's or Valve's is needed or included: bionic-linked tools link against generated
# stubs, SteamVR tools against the public OpenVR SDK.
#
# Runs as root inside a Holo aarch64 root with network (pacman installs the build tools):
#   WSL 2 + qemu-user binfmt, a chroot of Holo's system.rootfs.zst (slow), or on the headset
# usage: build-native.sh <repo dir> <output .tar.zst>      (JOBS=n, default: the CPU count)
#        ENCORE=<folder with encore-engine and encore-cli>, from tools/build-encore.sh: without it the archive has no Encore
#
# Contents (paths in the image):
#   /opt/hybris        libhybris (+ android-headers) and libbionictls.so (src/bionictls)
#   /opt/monado        Monado @ MONADO_COMMIT + src/monado/quest1-monado.patch
#   /opt/quest1-freedreno   Mesa's OpenGL for the Adreno, for Desktop mode (src/freedreno-mesa)
#   /usr/local/share/quest1/dxvk-sarek, games   Direct3D (DXVK-Sarek + dxvk/quest1.patch) and what a PC game gets (src/steamgames)
#   /opt/quest1-steamvr/quest1   driver_quest1 (src/steamvr-quest1) and its resources
#   /usr/local/lib     libVkLayer_quest1_steamvr_compat.so (src/vklayer-steamvr),
#                      libquest1_v4l2.so and libquest1_vlcfix.so (src/v4l2shim), libquest1_rpspectator.so, libquest1_gamescopeid.so,
#                      libquest1_texhold.so (src/texhold), libquest1_steamhold.so (src/steamhold),
#                      dri/quest1_drv_video.so and libquest1_gbm.so (src/vaapi),
#                      libquest1_memtrim.so (src/memtrim), libquest1_sdpmtu.so (src/btsdpmtu), libquest1_smblinks.so (src/smblinks),
#                      qt6/plugins/ksystemstats (src/ksysgpu), ladspa/quest1_denoise.so (src/q1denoise)
#   /usr/local/share/quest1/chromium-hwvideo   the Flatpak Chromium's extension (src/chromium-hwvideo)
#   /usr/local/sbin/q1-memguard (src/memguard), /usr/local/sbin/q1-hangwatch (src/hangwatch), /usr/local/sbin/q1-led (src/q1led)
#   /usr/local/sbin/mount.exfat-fuse (fuse-exfat), /usr/local/bin/ntfs-3g   USB drives in exFAT and NTFS
#   /usr/local/bin/fastfetch            the project's own build of it (Holo has no package)
#   /usr/local/lib/encore               Encore (src/encore) and its engine (src/questgames), with ENCORE= (device/holo-encore.sh)
#   /usr/local/lib/metapc               Meta PC games (src/metapc), with ENCORE= too: it is in the same window (device/holo-metapc.sh)
#   /usr/local/lib/quest1-vk, quest1-vk-steam   the Vulkan shim (vrcompositor; Steam's webhelper + vkredirect)
#   /usr/local/lib/q1track/q1trackd, /data/local/tmp/{libq1camtap,libq1wmrhal,libq1jedi,libq1pmclient}.so   bionic tools (src/q1track, src/camtap, src/q1pmclient)
#   /usr/local/lib/q1track/q1engines.so, q1hexagon.so                   the v72 hands (src/q1track)
#   /usr/local/lib/q1splash/q1splash, /usr/local/bin/{ovrstub,q1black,xscreen,q1screencast,
#   q1-ptprovider,q1-perfhud,q1-pairing,vrdash,q1desktop,q1apps}, /usr/local/libexec/q1-pair-hal (src/q1pairing), /usr/local/libexec/q1wmrd (src/q1wmr)
# To check against the development headset (built by hand there, recipe not recorded until now):
#   the libhybris commit, Monado's CMake options, the vrcompositor shim (here the same build as Steam's).
set -eo pipefail
R=$(cd "$1" && pwd); OUT=$(realpath -m "$2")
J=${JOBS:-$(nproc)}
W=${W:-/var/tmp/q1native}; D=$W/dest; S=$W/src
HYBRIS=https://github.com/libhybris/libhybris;           HYBRIS_COMMIT=7079712a42ea2754adf747e70c6cc75764c8596e
AHEADERS=https://github.com/Halium/android-headers;     AHEADERS_COMMIT=217a38e92cc64a96b4d1ac7469f30827d84485d3 # halium-11.0
MONADO=https://gitlab.freedesktop.org/monado/monado.git; MONADO_COMMIT=cfa6078b8d7f368fa5296f540a436d59833e496c
OPENVR=https://github.com/ValveSoftware/openvr;          OPENVR_TAG=v2.15.6
SAREK=https://github.com/pythonlover02/DXVK-Sarek;       SAREK_COMMIT=7c76eed915ee4b9f88039adf3afd7723a5c6eea8 # v1.15.0
# exFAT and NTFS drives through FUSE (Linux 4.4 has neither driver): release tarballs, checked
EXFAT_VER=1.4.0; EXFAT=https://github.com/relan/exfat/releases/download/v$EXFAT_VER/fuse-exfat-$EXFAT_VER.tar.gz
EXFAT_SHA256=a1cfedc55e0e7a12c184605aa0f0bf44b24a3fb272449b20b2c8bbe6edb3001e
NTFS3G_VER=2022.10.3; NTFS3G=https://download.tuxera.com/opensource/ntfs-3g_ntfsprogs-$NTFS3G_VER.tgz
NTFS3G_SHA256=f20e36ee68074b845e3629e6bced4706ad053804cbaf062fbae60738f854170c
# fastfetch, for the terminal (the owner, 2026-12-24): MIT, not in Holo's repositories; their arm64 build (glibc), 2.6 MB
FASTFETCH_VER=2.73.1; FASTFETCH=https://github.com/fastfetch-cli/fastfetch/releases/download/$FASTFETCH_VER/fastfetch-linux-aarch64.tar.gz
FASTFETCH_SHA256=3bec241616475d39bc98d1e039e6e01ebc5ed108a990f5daedd0f7f35159c9d6
# Mesa Freedreno (FD540) over KGSL for host OpenGL / GLES (docs/freedreno-kgsl.md)
MESA_VER=25.2.7; MESA=https://archive.mesa3d.org/mesa-$MESA_VER.tar.xz
MESA_SHA256=b40232a642011820211aab5a9cdf754e106b0bce15044bc4496b0ac9615892ad

step() { echo "@step {\"step\": \"$1\"}"; echo "== $1"; }
# Five tries for each download: a fetch from github.com failed now and then on the CI runners (2026-12-18, twice for
# OpenVR; the same run passed when started again).
fetch() { # url ref dir: a shallow checkout of one commit or tag
	[ -d "$3/.git" ] || { git init -q "$3"; git -C "$3" remote add origin "$1"; }
	for try in 1 2 3 4 5; do
		git -C "$3" fetch -q --depth 1 origin "$2" && break
		[ $try = 5 ] && return 1
		echo "fetch of $1 failed (try $try of 5)" >&2
		sleep $((try * 10))
	done
	git -C "$3" checkout -q -f FETCH_HEAD && git -C "$3" clean -qfdx
}
fetch_tar() { # url sha256 dir: a release tarball (it has its configure script), checked against its hash
	curl -fsSL --retry 6 --retry-delay 20 --retry-all-errors -o "$3.tar.gz" "$1"
	echo "$2  $3.tar.gz" | sha256sum -c --quiet
	rm -rf "$3"; mkdir -p "$3"; tar -xzf "$3.tar.gz" -C "$3" --strip-components=1
}

step deps
grep -q '^DisableSandbox' /etc/pacman.conf || sed -i 's/^\[options\]/[options]\nDisableSandbox/' /etc/pacman.conf
# Three tries: Valve's package server sometimes cuts a download short (2026-12-18, prebuilt run on 5aba9d1:
# "end of response with 164 bytes missing", and pacman upgraded nothing); a new try resumes the partial file.
n=0
until pacman -Sy --needed --noconfirm --disable-download-timeout $(sed 's/#.*//' "$R/tools/native-deps.txt"); do
	n=$((n + 1)); [ $n -lt 3 ] || exit 1
	echo "build-native: pacman failed, try $((n + 1)) of 3 in 20 s"; sleep 20
done
rm -rf "$D"; mkdir -p "$D" "$S"
export PKG_CONFIG_PATH=$D/opt/hybris/lib/pkgconfig
# The builds below need libhybris at its final path, /opt/hybris, so this one replaces the root's for the build. On a
# headset that runs SteamOS that is the live one: it is put back at the end, whatever happens (2026-12-09: a build on
# the development headset left this one, without libbionictls.so, and Monado crashed at each start until the archive's
# /opt/hybris was put in place).
if [ -e /opt/hybris ] && [ ! -e $W/hybris-live ]; then mv /opt/hybris $W/hybris-live; fi
trap '[ -e $W/hybris-live ] && { rm -rf /opt/hybris; mv $W/hybris-live /opt/hybris; }' EXIT

step libhybris
fetch $AHEADERS $AHEADERS_COMMIT $S/android-headers
fetch $HYBRIS $HYBRIS_COMMIT $S/libhybris
# the Quest 1 runs Android 10: the halium-11.0 headers with their version set to 10
mkdir -p $D/opt/hybris/include/android /opt/hybris/include
cp -a $S/android-headers/. $D/opt/hybris/include/android/; rm -rf $D/opt/hybris/include/android/.git
sed -i 's/^#define ANDROID_VERSION_MAJOR .*/#define ANDROID_VERSION_MAJOR 10/' $D/opt/hybris/include/android/android-version.h
rm -rf /opt/hybris/include/android; ln -sfn $D/opt/hybris/include/android /opt/hybris/include/android
cd $S/libhybris/hybris
./autogen.sh --prefix=/opt/hybris --enable-arch=arm64 --enable-adreno-quirks --enable-wayland \
	--with-android-headers=/opt/hybris/include/android \
	--with-default-hybris-ld-library-path=/vendor/lib64/egl:/vendor/lib64/hw:/vendor/lib64:/system/lib64:/apex/com.android.runtime/lib64/bionic >/dev/null
# GCC 14+: implicit declarations are errors; some of libhybris's tests (test_audio) rely on them
make -j$J CFLAGS="-g -O2 -DVK_ENABLE_BETA_EXTENSIONS -Wno-error=implicit-function-declaration -Wno-error=int-conversion -Wno-error=incompatible-pointer-types" >/dev/null
make install DESTDIR=$D >/dev/null
# the other builds find libhybris at its final path
rm -rf /opt/hybris; cp -a $D/opt/hybris /opt/hybris
# NDK-style <android/hardware_buffer.h> for Monado's AHardwareBuffer path (src/qbridge/monado/apply_ahb.sh)
H=$D/opt/hybris/include/ahb/android; mkdir -p $H
sed -e '/^#if __ANDROID_API__ >= [0-9]*/d' -e '/^#endif \/\/ __ANDROID_API__/d' -e 's/ __INTRODUCED_IN([0-9]*)//' \
	/opt/hybris/include/android/android/hardware_buffer.h > $H/hardware_buffer.h
cp "$(find /opt/hybris/include/android -name rect.h -path '*android/rect.h' | head -1)" $H/
rm -rf /opt/hybris; cp -a $D/opt/hybris /opt/hybris

step ours
cd "$R/src"
cc() { gcc -std=gnu11 -O2 -Wall -Wno-unused-parameter "$@"; }
# kernel uapi of the Quest's display driver, as <linux/msm_mdp*.h>
INC=$W/inc; mkdir -p $INC/linux; cp monado/src/xrt/compositor/main/msm/linux/msm_mdp*.h $INC/linux/
HY="-I$INC -I/opt/hybris/include -L/opt/hybris/lib -Wl,-rpath,/opt/hybris/lib -lhybris-common"
install -d $D/opt/hybris/lib $D/usr/local/bin $D/usr/local/lib/q1splash $D/usr/local/lib/q1track \
	$D/usr/local/lib/quest1-vk $D/usr/local/lib/quest1-vk-steam $D/data/local/tmp
cc -shared -fPIC -o $D/opt/hybris/lib/libbionictls.so bionictls/bionictls.c bionictls/bionicprops.c -ldl -lpthread
cc -fPIC -shared -fvisibility=hidden -Wextra -Wno-missing-field-initializers -Wno-format-truncation \
	-Imonado/src/xrt/compositor/main/msm -Imonado/src/xrt/compositor/main \
	-o $D/usr/local/lib/libVkLayer_quest1_steamvr_compat.so vklayer-steamvr/quest1_compat.c -lpthread -lm -ldl -Wl,-z,defs
# -z nodelete: Chromium unloads Vulkan after probing it and loads it again for ANGLE
cc -fPIC -shared -fvisibility=hidden -Wl,-soname,libvulkan.so.1 -Wl,-z,nodelete \
	-o $D/usr/local/lib/quest1-vk-steam/libvulkan.so.1 vklayer-steamvr/quest1_vkshim.c vklayer-steamvr/quest1_vkshim_bc.c \
	vklayer-steamvr/quest1_wsi_x11.c \
	-ldl -lpthread -lxcb -lxcb-shm
cp $D/usr/local/lib/quest1-vk-steam/libvulkan.so.1 $D/usr/local/lib/quest1-vk/libvulkan.so.1
cc -fPIC -shared -o $D/usr/local/lib/quest1-vk-steam/libquest1_vkredirect.so vklayer-steamvr/quest1_vkredirect.c -ldl
# FEX drops LD_PRELOAD and keeps LD_AUDIT. This library is that audit interface, and it
# stays inert unless the executable is FEX.
cc -std=gnu11 -O2 -Wall -fPIC -shared -o $D/usr/local/lib/libquest1_fextls.so fextls/quest1_fextls.c \
	-ldl -lpthread
# Hardware video on msm_vidc behind the mainline V4L2 API: Steam's Remote Play encoder (preloaded by steam-q1) and
# the decoder for FFmpeg's v4l2m2m decoders (q1-hwdec)
cc -fPIC -shared -fvisibility=hidden -Wextra -o $D/usr/local/lib/libquest1_v4l2.so v4l2shim/quest1_v4l2.c \
	v4l2shim/quest1_vdec.c v4l2shim/quest1_streamclient.c v4l2shim/quest1_vrlink.c -lpthread -lm
# Steam's stream client on ANGLE: its libEGL.so.1 and libGL.so.1, the DRM display in name only that is its
# libdrm.so.2, and its libopenvr_api.so (device/holo-steam-session.sh links them into /usr/local/lib/quest1-streamclient)
cc -fPIC -shared -fvisibility=hidden -Wextra -o $D/usr/local/lib/libquest1_angle_egl.so v4l2shim/quest1_angle_egl.c -ldl
cc -fPIC -shared -fvisibility=hidden -Wextra -o $D/usr/local/lib/libquest1_streamdrm.so v4l2shim/quest1_streamdrm.c
cc -fPIC -shared -fvisibility=hidden -Wextra -o $D/usr/local/lib/libquest1_streamovr.so v4l2shim/quest1_streamovr.c -ldl \
	-lpthread
# VA-API on the venus decoder (quest1_drv_video.so, libva's driver "quest1"), and the GBM device and render node
# that Chromium wants for it on X11 (libquest1_gbm.so): the Flatpak Chromium's hardware video (device/holo-flatpak-gpu.sh)
install -d $D/usr/local/lib/dri $D/usr/local/share/quest1
cc -O2 -fPIC -shared -fvisibility=hidden -Wextra -Wno-unused-parameter -o $D/usr/local/lib/dri/quest1_drv_video.so \
	vaapi/quest1_drv_video.c -ldl -lpthread
cc -O2 -fPIC -shared -fvisibility=hidden -Wextra -Wno-unused-parameter -o $D/usr/local/lib/libquest1_gbm.so vaapi/quest1_gbm.c \
	-ldl -lpthread
cp -r chromium-hwvideo $D/usr/local/share/quest1/chromium-hwvideo
# VLC's libavcodec 58 and the v4l2m2m decoders: the timestamps (q1-vlc preloads it)
cc -fPIC -shared -fvisibility=hidden -Wextra -o $D/usr/local/lib/libquest1_vlcfix.so v4l2shim/quest1_vlcfix.c -ldl
# Remote Play spectator: the PC's input, cursor and gamepads kept out of the headset, Steam's VR stream fed with
# Monado's spectator frames (IVROverlayView proxy; preloaded by steam-q1)
cc -O2 -fPIC -shared -fvisibility=hidden -Wextra -o $D/usr/local/lib/libquest1_rpspectator.so rpspectator/quest1_rpspectator.c \
	rpspectator/quest1_overlayview.c -ldl -lpthread
# Steam's UI renderers give the heap they freed back to the system (preloaded by steam-q1)
cc -std=gnu11 -O2 -fPIC -shared -fvisibility=hidden -Wall -Wextra -o $D/usr/local/lib/libquest1_memtrim.so \
	memtrim/quest1_memtrim.c -ldl -lpthread
# the headset's files on the PC: links are never followed when a folder is deleted (preloaded into smbd by quest1-pc)
cc -std=gnu11 -O2 -fPIC -shared -fvisibility=hidden -Wall -Wextra -o $D/usr/local/lib/libquest1_smblinks.so smblinks/smblinks.c -ldl
# bluetoothd's SDP channels with a large MTU: the WMR controllers' records in one answer (device/holo-bluetooth.sh)
cc -std=gnu11 -O2 -fPIC -shared -fvisibility=hidden -Wall -Wextra -o $D/usr/local/lib/libquest1_sdpmtu.so \
	btsdpmtu/quest1_sdpmtu.c -ldl
# The fan's noise out of the microphone: a LADSPA plugin for PipeWire's filter-chain (device/holo-audio.sh)
install -d $D/usr/local/lib/ladspa
cc -std=gnu11 -O2 -fPIC -shared -fvisibility=hidden -Wall -Wextra -o $D/usr/local/lib/ladspa/quest1_denoise.so \
	q1denoise/quest1_denoise.c -lm
# Ends the biggest app when memory runs out, before the headset freezes (device/holo-perf.sh)
mkdir -p $D/usr/local/sbin
cc -std=gnu11 -O2 -Wall -Wextra -o $D/usr/local/sbin/q1-memguard memguard/q1_memguard.c
# What blocks the headset, into the kernel log (device/holo-perf.sh)
cc -std=gnu11 -O2 -Wall -Wextra -o $D/usr/local/sbin/q1-hangwatch hangwatch/q1_hangwatch.c
# The shutdown environment runs in RAM after the root filesystem is gone.
cc -std=gnu11 -static -O2 -Wall -Wextra -s -o "$D/usr/local/sbin/q1charger" "$R/initrd/q1charger.c" -lm
# The power LED and its effects (device/holo-battery.sh installs its unit)
cc -std=gnu11 -O2 -Wall -Wextra -o $D/usr/local/sbin/q1-led q1led/q1led.c -lm
# Remote Play's capture: the ScreenCast portal backend for Steam's X screen (device/holo-steam-session.sh installs
# its portal and D-Bus files)
gcc -std=gnu11 -O3 -Wall -Wextra -o $D/usr/local/bin/q1screencast q1screencast/q1screencast.c \
	$(pkg-config --cflags --libs libpipewire-0.3 libsystemd x11 xext xdamage xfixes)
cc -Wextra -o $D/usr/local/bin/ovrstub ovrstub/ovrstub.c
gcc -O2 -Wall -o $D/usr/local/bin/q1black q1black/q1black.c $HY
gcc -O2 -Wall -o $D/usr/local/lib/q1splash/q1splash q1splash/q1splash.c $HY
gcc -O2 -Wall -o $D/usr/local/lib/q1splash/q1logo q1splash/q1logo.c -I$INC # (no libhybris: before gralloc)
gcc -O2 -o $D/usr/local/bin/xscreen xscreen/xscreen.c xscreen/gamepad.c -lopenxr_loader -lvulkan -lm

# bionic tools: linked against stubs of bionic's libc.so/libdl.so (the symbols they import; data objects are
# FILE pointers, 8 bytes as in bionic), resolved by Meta's real ones at run time
B=$W/bionic; mkdir -p $B
gcc -std=gnu11 -O2 -fPIE -mno-outline-atomics -fno-stack-protector -U_FORTIFY_SOURCE -c -o $B/q1trackd.o q1track/q1trackd.c
gcc -std=gnu11 -O2 -fPIE -mno-outline-atomics -fno-stack-protector -U_FORTIFY_SOURCE -c -o $B/q1handsd.o q1track/q1handsd.c
gcc -std=gnu11 -O2 -fPIC -mno-outline-atomics -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-c -o $B/camtap.o camtap/camtap.c
gcc -std=gnu11 -O2 -fPIC -mno-outline-atomics -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-c -o $B/q1wmrhal.o q1track/q1wmrhal.c
gcc -std=gnu11 -O2 -fPIC -mno-outline-atomics -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-c -o $B/q1jedi.o q1track/q1jedi.c
for o in q1engines q1hexagon; do # trackingservice's engine library, the v72 engine's libhexagon.so (hand-tracking.md 17)
	gcc -std=gnu11 -O2 -fPIC -mno-outline-atomics -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
		-c -o $B/$o.o q1track/$o.c
done
# Math functions go to a libm.so stub: bionic's libc does not export them, so a binary that looks for sqrtf in
# libc.so fails at start ("cannot locate symbol", first outside install, 2026-11-21; src/q1track/build.sh, the
# headset's own recipe, links bionic's libm.so too). Which symbols are libm's: those glibc's libm exports.
nm -u $B/q1trackd.o $B/q1handsd.o $B/camtap.o $B/q1wmrhal.o $B/q1jedi.o $B/q1engines.o $B/q1hexagon.o | awk 'NF==2{print $2}' | sort -u > $B/syms
# The stubs would hide it: gcc's own helpers for atomics are not in bionic, and the program would not start (q1handsd, 2026-12-23:
# no hands, and the tracking's start counted as failed; found by the first update of a real installed headset)
if grep '^__aarch64_' $B/syms; then echo "compiled without -mno-outline-atomics (above)" >&2; exit 1; fi
nm -D --defined-only /usr/lib/libm.so.6 | awk '{sub(/@.*/, "", $3); print $3}' | sort -u > $B/libm-exports
grep -Fxf $B/libm-exports $B/syms > $B/msyms || true
{ grep -E '^(stdin|stdout|stderr|environ)$' $B/syms | sed 's/.*/void *&;/'
  grep -vE '^(stdin|stdout|stderr|environ|dl[a-z_]*|android_dlopen_ext)$' $B/syms | grep -vFxf $B/msyms |
	sed 's/.*/void &(void) {}/'; } > $B/libc.c
grep -E '^(dl[a-z_]*|android_dlopen_ext)$' $B/syms | sed 's/.*/void &(void) {}/' > $B/libdl.c
sed 's/.*/void &(void) {}/' $B/msyms > $B/libm.c
gcc -w -shared -nostdlib -Wl,-soname,libc.so -o $B/libc.so $B/libc.c
gcc -w -shared -nostdlib -Wl,-soname,libdl.so -o $B/libdl.so $B/libdl.c
gcc -w -shared -nostdlib -Wl,-soname,libm.so -o $B/libm.so $B/libm.c
BL="$B/libc.so $B/libdl.so $B/libm.so"
gcc -fPIE -pie -nostdlib -nostartfiles -Wl,--dynamic-linker=/system/bin/linker64 -Wl,-z,now -Wl,--no-undefined \
	-Wl,--allow-shlib-undefined -o $D/usr/local/lib/q1track/q1trackd $B/q1trackd.o $BL
gcc -fPIE -pie -nostdlib -nostartfiles -Wl,--dynamic-linker=/system/bin/linker64 -Wl,-z,now -Wl,--no-undefined \
	-Wl,--allow-shlib-undefined -o $D/usr/local/lib/q1track/q1handsd $B/q1handsd.o $BL
install -D -m 755 ../device/q1-vrapi-extract.sh $D/usr/local/sbin/q1-vrapi-extract
gcc -shared -nostdlib -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o $D/data/local/tmp/libq1camtap.so $B/camtap.o $BL
# preloaded into Meta's cnss-daemon, so that the Wi-Fi does not start 5 s late (device/holo-android-modem.sh)
gcc -std=gnu11 -O2 -Wall -Wextra -fPIC -mno-outline-atomics -fno-stack-protector -shared -nostdlib -o $D/data/local/tmp/libq1pmclient.so \
	q1pmclient/quest1_pmclient.c
# the CONTROLLER frames' exposure for the WMR controllers (device/holo-wmr.sh preloads it into the sensors HAL); libgcc for the helpers
# gcc may call (bionic's libc does not export them)
gcc -shared -nostdlib -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o $D/data/local/tmp/libq1wmrhal.so $B/q1wmrhal.o $BL $(gcc -print-libgcc-file-name)
# Quest 2 controllers (device/holo-android-tracking.sh preloads it into the sensors HAL and trackingservice)
gcc -shared -nostdlib -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o $D/data/local/tmp/libq1jedi.so $B/q1jedi.o $BL
# q1engines: in the global group (-z global, see q1engines.c); q1hexagon: Meta's libhexagon.so and what it needs as
# dependencies (empty stubs here: q1hexagon reaches them by dlsym only)
gcc -shared -nostdlib -Wl,-soname,libtrackingengines.so -Wl,-z,global -Wl,-z,now -Wl,--no-undefined \
	-Wl,--allow-shlib-undefined -o $D/usr/local/lib/q1track/q1engines.so $B/q1engines.o $BL
for l in libhexagon liblog libadsprpc_system; do gcc -w -shared -nostdlib -Wl,-soname,$l.so -o $B/$l.so -x c /dev/null; done
gcc -shared -nostdlib -Wl,-soname,libq1hexagon72.so -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-Wl,--no-as-needed -o $D/usr/local/lib/q1track/q1hexagon.so $B/q1hexagon.o $B/libhexagon.so $B/liblog.so \
	$B/libadsprpc_system.so $BL

step steamvr
fetch $OPENVR $OPENVR_TAG $S/openvr
OVR="-I$S/openvr/headers -L$S/openvr/bin/linuxarm64 -l:libopenvr_api.so -Wl,-rpath,/opt/steamvr/bin/linuxarm64 -Wl,--allow-shlib-undefined"
V=$D/opt/quest1-steamvr/quest1
install -d $V/bin/linuxarm64 $V/resources/input $V/resources/settings
cd "$R/src/steamvr-quest1"
g++ -std=c++17 -O3 -fno-math-errno -fno-trapping-math -fPIC -shared -fvisibility=hidden -Wall -Wno-missing-field-initializers -I$S/openvr/headers \
	-o $V/bin/linuxarm64/driver_quest1.so driver_quest1.cpp chaperone_frame.cpp controllers.cpp hands.cpp battery.cpp camera.cpp \
	stereo_depth.cpp stereo_dense.cpp wmr.cpp -ldl -lpthread -static-libstdc++ -static-libgcc -Wl,--no-undefined
cp quest1/driver.vrdrivermanifest $V/; cp quest1/resources/input/*.json $V/resources/input/
cp quest1/resources/settings/*.vrsettings quest1/resources/settings/*.json $V/resources/settings/
install -d $V/resources/icons; cp quest1/resources/icons/*.svg $V/resources/icons/
# the WMR controllers' render models, from the immersive-web WebXR input profiles (MIT): pinned files, converted
while read -r url sha; do
	case "$url" in ''|'#'*) continue ;; esac
	f=$S/wmr-models/$(basename "$(dirname "$url")")-$(basename "$url")
	case "$url" in *profile.json) f=$S/wmr-models/$(basename "$(dirname "$url")").profile.json ;; esac
	mkdir -p $S/wmr-models; [ -f "$f" ] || { curl -fsSL --retry 6 --retry-delay 20 --retry-all-errors -o "$f.part" "$url" && mv "$f.part" "$f"; }
	echo "$sha  $f" | sha256sum -c --quiet
done < wmr-models.txt
install -d $V/resources/rendermodels; python3 mkwmrmodel.py $S/wmr-models $V/resources/rendermodels
g++ -std=c++17 -O2 -o $D/usr/local/bin/vrdash vrdash.cpp $OVR
cd "$R/src/camtap"
g++ -std=c++17 -O3 -fno-math-errno -fno-trapping-math -o $D/usr/local/bin/q1-ptprovider ptprovider.cpp $OVR -ldl
# the dashboard's camera test, preloaded into vrwebhelper (device/holo-steamvr.sh)
# (headers only: it takes the real VR_GetGenericInterface with dlsym(RTLD_NEXT), it must not link libopenvr_api)
g++ -std=c++17 -O2 -fPIC -shared -o $D/usr/local/lib/libq1trackedcam.so q1_trackedcam_shim.cpp -I$S/openvr/headers -ldl
# Steam's Performance Overlay Level as a head-locked overlay (device/holo-frame-perf.sh)
cd "$R/src/q1perfhud"
g++ -std=c++17 -O2 -Wall -o $D/usr/local/bin/q1-perfhud q1perfhud.cpp $OVR -ldl -lX11 -lXext
# Steam's Add controllers page for the Touch controllers (device/holo-pairing.sh)
cd "$R/src/q1pairing"
g++ -std=c++17 -O2 -Wall -o $D/usr/local/bin/q1-pairing q1pairing.cpp $OVR
# its pairing step: the sensors HAL's IControllerManagementClient over /dev/hwbinder (plain C, no library)
install -d $D/usr/local/libexec
gcc -std=gnu11 -O2 -Wall -o $D/usr/local/libexec/q1-pair-hal q1pairhal.c
# Windows Mixed Reality motion controllers over Bluetooth (device/holo-wmr.sh)
cd "$R/src/q1wmr"
g++ -std=c++17 -O2 -Wall -pthread -o $D/usr/local/libexec/q1wmrd q1wmrd.cpp
# Meta hand tracking overlays: the hand meshes and the floating system button (device/holo-hands.sh)
cd "$R/src/q1handviz"
g++ -std=c++17 -O2 -Wall -o $D/usr/local/bin/q1-handviz q1handviz.cpp $OVR -ldl
# Plat_IsGamescope() true for the quick menu's Performance tab only (device/holo-frame-perf.sh)
gcc -O2 -Wall -shared -fPIC -o $D/usr/local/lib/libquest1_gamescopeid.so "$R/src/gamescopeid/gamescopeid.c" -ldl
# preloaded into vrcompositor: what it deletes too early no longer crashes it (device/holo-steamvr.sh)
gcc -std=gnu11 -O2 -Wall -Wextra -shared -fPIC -fvisibility=hidden -o $D/usr/local/lib/libquest1_texhold.so "$R/src/texhold/texhold.c"
# preloaded into vrserver: Steam ending no longer ends SteamVR (device/holo-steamvr.sh)
gcc -std=gnu11 -O2 -Wall -Wextra -shared -fPIC -fvisibility=hidden -o $D/usr/local/lib/libquest1_steamhold.so "$R/src/steamhold/steamhold.c"
# desktop mode: a nested Plasma's Xvfb as the SteamVR overlay gamescope would make (device/holo-desktop.sh)
cd "$R/src/q1desktop"
g++ -std=c++17 -O2 -Wall -o $D/usr/local/bin/q1desktop q1desktop.cpp $OVR -ldl -lX11 -lXdamage -lXtst -linput -ludev -lwayland-client -lxkbcommon
# apps started by Steam ("+" menu): each in its own overlay, Steam's X display covered (device/holo-desktop.sh)
g++ -std=c++17 -O2 -Wall -o $D/usr/local/bin/q1apps q1apps.cpp $OVR -ldl -lX11 -lX11-xcb -lxcb -lXext -lXdamage \
	-lXfixes -lXcomposite -lXtst -linput -ludev
# System Monitor's GPU sensors (kgsl): replaces ksystemstats' DRM-only GPU plugin (device/holo-desktop.sh)
cmake -S "$R/src/ksysgpu" -B $W/ksysgpu -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local >/dev/null
cmake --build $W/ksysgpu -j$J >/dev/null
DESTDIR=$D cmake --install $W/ksysgpu >/dev/null

# Encore, the app for the Quest games one owns; its engine is built apart (tools/build-encore.sh: another compiler, 20 min)
if [ -n "${ENCORE:-}" ]; then
	step encore
	install -d $D/usr/local/lib/encore
	install -m 755 "$ENCORE/encore-engine" "$ENCORE/encore-cli" $D/usr/local/lib/encore/
	cd "$R/src/encore"
	g++ -std=c++17 -O2 -Wall -o $D/usr/local/lib/encore/encore-app main.cpp view.cpp picture.cpp \
		$(pkg-config --cflags --libs pangocairo cairo-xlib x11 libwebp libturbojpeg)
	# the head as it will be when a game's picture is seen: an OpenXR layer in the games' process (device/holo-encore.sh has its manifest)
	g++ -std=c++17 -O2 -Wall -fPIC -shared -fvisibility=hidden -o $D/usr/local/lib/libquest1_xr_ahead.so "$R/src/xr-ahead/xr_ahead.cpp"
	# the PC games of Meta's store, in the same window: its programs for a game's start, and what stands behind Meta's own libraries
	step metapc
	M=$D/usr/local/lib/metapc
	install -d $M
	cd "$R/src/metapc"
	gcc -std=gnu11 -O2 -Wall -Wextra -o $M/metapc-run metapc-run.c
	x86_64-w64-mingw32-gcc -O2 -Wall -s -mwindows -o $M/metapc-start.exe metapc-start.c -lshell32
	for b in 64 32; do
		if [ $b = 64 ]; then C=x86_64-w64-mingw32-gcc; else C="i686-w64-mingw32-gcc -mstackrealign -msse2 -mfpmath=sse -Wl,--kill-at"; fi
		$C -O2 -Wall -s -static-libgcc -shared -o $M/LibOVRRTImpl${b}_1.dll quest1_ovr.c -ld3d11 -ldxguid -luuid -lws2_32
		$C -O2 -Wall -s -static-libgcc -shared -o $M/LibOVRPlatformImpl${b}_1.dll quest1_ovrplatform.c -lws2_32
	done
fi

step monado
fetch $MONADO $MONADO_COMMIT $S/monado
cd $S/monado
git apply "$R/src/monado/quest1-monado.patch"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX=/opt/monado \
	-DBUILD_TESTING=OFF -DBUILD_DOC=OFF >/dev/null
ninja -C build -j$J >/dev/null
DESTDIR=$D cmake --install build >/dev/null

step freedreno
curl -fsSL --retry 6 --retry-delay 20 --retry-all-errors -o "$S/mesa-$MESA_VER.tar.xz" "$MESA"
echo "$MESA_SHA256  $S/mesa-$MESA_VER.tar.xz" | sha256sum -c --quiet
rm -rf "$S/mesa-$MESA_VER"; tar -xf "$S/mesa-$MESA_VER.tar.xz" -C "$S"
cd "$S/mesa-$MESA_VER"
patch -p1 < "$R/src/freedreno-mesa/quest1-mesa-kgsl.patch" >/dev/null
meson setup build --prefix=/opt/quest1-freedreno -Dbuildtype=release \
	-Dgallium-drivers=freedreno -Dfreedreno-kmds=kgsl -Dvulkan-drivers= \
	-Dplatforms=x11,wayland -Dglx=dri -Degl=enabled -Dgles1=disabled -Dgles2=enabled \
	-Dgbm=enabled -Dllvm=disabled -Dglvnd=enabled -Dvideo-codecs= \
	-Dgallium-va=disabled -Dgallium-vdpau=disabled -Dintel-rt=disabled -Dandroid-libbacktrace=disabled >/dev/null
ninja -C build -j$J >/dev/null
DESTDIR=$D ninja -C build install >/dev/null
ln -sf libdril_dri.so $D/opt/quest1-freedreno/lib/dri/swrast_dri.so

step drives
# USB drives in exFAT and NTFS (device/holo-desktop.sh links them as mount.exfat / mount.ntfs for udisks)
fetch_tar $EXFAT $EXFAT_SHA256 $S/fuse-exfat
cd $S/fuse-exfat
./configure --prefix=/usr/local >/dev/null # fuse3
make -j$J >/dev/null
install -Dm755 fuse/mount.exfat-fuse $D/usr/local/sbin/mount.exfat-fuse
fetch_tar $NTFS3G $NTFS3G_SHA256 $S/ntfs-3g
cd $S/ntfs-3g
# its own FUSE (fuse-lite) and libntfs-3g linked in: one binary, only libc
./configure --prefix=/usr/local --disable-ntfsprogs --disable-ldconfig --disable-shared --with-fuse=internal \
	--disable-mtab >/dev/null
make -j$J >/dev/null
install -Dm755 src/ntfs-3g $D/usr/local/bin/ntfs-3g

step fastfetch
fetch_tar $FASTFETCH $FASTFETCH_SHA256 $S/fastfetch
install -Dm755 $S/fastfetch/usr/bin/fastfetch $D/usr/local/bin/fastfetch
install -Dm644 $S/fastfetch/usr/share/licenses/fastfetch/LICENSE $D/usr/local/share/licenses/fastfetch/LICENSE
install -Dm644 $S/fastfetch/usr/share/bash-completion/completions/fastfetch $D/usr/local/share/bash-completion/completions/fastfetch

step locales
# the system's languages (47 MB, 9 in the archive): 80 s of all the headset's fast cores otherwise (device/holo-locale.sh)
Q1_LOCALE_ROOT=$D sh "$R/device/holo-locale.sh" install
rm -f $D/etc/locale.gen; rmdir $D/etc 2>/dev/null || true

step dxvk
# Direct3D for the PC games that Steam starts, x86 libraries: 7 min on 6 CPUs
fetch $SAREK $SAREK_COMMIT $S/dxvk-sarek
C=$D/usr/local/share/quest1/games
install -d $C
JOBS=$J "$R/src/steamgames/dxvk/build.sh" $S/dxvk-sarek $D/usr/local/share/quest1/dxvk-sarek >/dev/null
install -m755 "$R/src/steamgames/q1-proton" $C/
cc -fPIC -shared -fvisibility=hidden -Wextra -o $C/libquest1_games.so "$R/src/steamgames/quest1_games.c" -ldl
# Steam Audio's simulation thread, paused beside a game (device/holo-steam-session.sh, q1-proton)
cc -std=gnu11 -O2 -Wall -Wextra -o $C/q1-sndsim "$R/src/steamgames/q1_sndsim.c"

step package
rm -rf $D/usr/local/include $D/usr/local/lib/pkgconfig $D/usr/local/lib/cmake $D/opt/monado/include $D/opt/quest1-freedreno/include $D/opt/quest1-freedreno/lib/pkgconfig
find $D -name '*.a' -delete; find $D -name '*.la' -delete
# no debug info in the image (Monado alone: 475 MB with it). An "if", not "&&": with "&&" a batch whose last file is
# not an ELF ends with status 1, find returns it and set -e stopped the build here without a message (2026-12-15, the
# first CI build: it depends on the order find lists the files in)
find $D -type f -exec sh -c 'for f; do if head -c4 "$f" | grep -q ELF; then strip --strip-debug "$f"; fi; done' sh {} +
mkdir -p $D/usr/lib
cat >$D/usr/lib/quest1-native.json <<EOF
{"repo": "$(git -c safe.directory='*' -C "$R" rev-parse HEAD 2>/dev/null || echo unknown)",
 "libhybris": "$HYBRIS_COMMIT", "android-headers": "$AHEADERS_COMMIT", "monado": "$MONADO_COMMIT",
 "openvr": "$OPENVR_TAG", "dxvk-sarek": "$SAREK_COMMIT",
 "fuse-exfat": "$EXFAT_VER", "ntfs-3g": "$NTFS3G_VER",
 "fastfetch": "$FASTFETCH_VER", "mesa": "$MESA_VER"}
EOF
mkdir -p "$(dirname "$OUT")"
tar -C $D --numeric-owner --owner=0 --group=0 -cf - . | zstd -19 -T0 -q -f -o "$OUT"
echo "built $OUT ($(stat -c %s "$OUT") bytes)"
