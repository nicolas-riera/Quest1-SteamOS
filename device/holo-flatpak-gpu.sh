#!/bin/sh
# The GPU and the hardware video decoder for the Flatpak Chromium (Steam's "Install Chromium", Discover), as Steam's
# own browser has them. docs/desktop.md, "Chromium: the GPU and hardware video".
#
# Without this, Chromium in its sandbox finds Mesa's llvmpipe, which it blocks: everything is drawn on one CPU thread,
# and YouTube at 720p60 or 1080p60 drops two thirds of its frames. With it:
#  - its GPU process draws on the Adreno through ANGLE's Vulkan backend, the way steam-webhelper-gpu does it for
#    Steam (device/holo-steam-session.sh): libhybris and the Android partitions it loads from are made visible in the
#    sandbox, our Vulkan shim takes the place of Chromium's libvulkan.so.1 (vkredirect), with the Vulkan layer for
#    dma-buf imports (QUEST1_VK_DMABUF) and the two device extensions today's ANGLE requires (QUEST1_VKSHIM_EMULATE);
#    libbionictls.so gives bionic the property area, which it refuses in the sandbox (src/bionictls/bionicprops.c);
#  - H.264 and VP9 are decoded by venus through VA-API (src/vaapi/quest1_drv_video.c), its frames shown without a copy: the
#    render node, GBM and DRI3 that Chromium needs for that on X11 come from libquest1_gbm.so (src/vaapi/quest1_gbm.c);
#  - on YouTube, an extension of ours (src/chromium-hwvideo) hides AV1, decoded in software, and VP9, less
#    smooth than H.264 there, which YouTube would otherwise pick;
#  - its window's frames go to its dashboard overlay without X and without a CPU copy (QUEST1_WSI_DIRECT, the shim's
#    X11 WSI hands its swapchain images to q1apps: src/q1desktop/q1frames.h). Dropped frames at 1080p60 with the panels
#    on, idle / pointer over the player: 65 / 68 % -> 27-32 / 41-45 % (docs/desktop.md);
#  - Chromium composites in Vulkan (--use-vulkan, Skia on Vulkan) rather than through ANGLE's GL: its GPU main
#    thread, what bounded the video, is about 3 times less busy. Alternated A/B with the panels on, 1080p60
#    dropped idle / hover: ANGLE 41-44 / 55-58 %, Vulkan 27-37 / 33-42 % (2026-12-05, docs/desktop.md).
# The sandbox sees our libraries at /run/host/usr/local (host-os, read-only): always the installed ones.
# QUEST1_FLATPAK_GPU_APPS: the app ids to set up (default: org.chromium.Chromium); the flags file is Chromium's.
# Run as root: sh holo-flatpak-gpu.sh install      (uninstall: flatpak override --system --reset <app id>)
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }

APPS=${QUEST1_FLATPAK_GPU_APPS:-org.chromium.Chromium}
H=/run/host/usr/local/lib
for f in /usr/local/lib/dri/quest1_drv_video.so /usr/local/lib/libquest1_gbm.so \
	/usr/local/lib/quest1-vk-steam/libvulkan.so.1 /usr/local/share/quest1/chromium-hwvideo/manifest.json; do
	[ -e "$f" ] || echo "holo-flatpak-gpu: $f missing (tools/build-native.sh)" >&2
done

for a in $APPS; do
	flatpak override --system "$a" \
		--filesystem=/opt/hybris:ro --filesystem=/system:ro --filesystem=/vendor:ro --filesystem=/apex:ro \
		--filesystem=host-os:ro \
		--env=LD_PRELOAD=/opt/hybris/lib/libbionictls.so:$H/quest1-vk-steam/libquest1_vkredirect.so:$H/libquest1_gbm.so \
		--env=QUEST1_VK_REDIRECT=$H/quest1-vk-steam/libvulkan.so.1 \
		--env=QUEST1_VKSHIM_LAYER=$H/libVkLayer_quest1_steamvr_compat.so \
		--env=QUEST1_VKSHIM_WSI=1 --env=QUEST1_VKSHIM_EMULATE=1 --env=QUEST1_VK_DMABUF=1 \
		--env=QUEST1_VKSHIM_CACHED_READBACK=1 --env=QUEST1_VKSHIM_MAX_INFLIGHT=4 --env=QUEST1_VKSHIM_NO_MUTABLE=1 \
		--env=QUEST1_VKSHIM_MEM_CACHE=1 --env=QUEST1_WSI_DIRECT=1 \
		--env=LIBVA_DRIVER_NAME=quest1 --env=LIBVA_DRIVERS_PATH=$H/dri
done

# Chromium's flags: the Flatpak's launcher (cobalt) reads them from the app's config directory, one or more per line.
# Chromium keeps only the last --enable-features: every feature goes on the one line.
# The ANGLE ones are steam-webhelper-gpu's (the Adreno 540's broken dynamic vertex stride and flipped blits, Skia's
# stencil-then-cover drawing, the GPU memory budget). Our block is rewritten between its markers; the user's lines stay.
# --mse-video-buffer-size-limit-mb: what a page's media source may buffer ahead (Chromium's default, 150 MB, is for
# desktops). YouTube fills it: with five 1080p tabs over Steam and SteamVR, Chromium held 1330 MB (anonymous plus
# swap), its biggest tab 368 MB and growing; capped at 40 MB (still 50 s and more of 1080p60 ahead), 870 MB and
# 236 MB, MemAvailable 405-497 MB instead of 206-264 (2026-12-12). Compressed video gains nothing in zram either.
F=/home/steamos/.var/app/org.chromium.Chromium/config/chromium-flags.conf
install -d -o 1000 -g 1000 /home/steamos/.var /home/steamos/.var/app /home/steamos/.var/app/org.chromium.Chromium \
	/home/steamos/.var/app/org.chromium.Chromium/config
B='# --- Quest 1 (device/holo-flatpak-gpu.sh): the Adreno, and H.264 on the venus decoder'
E='# --- end of Quest 1'
{
	[ -f "$F" ] && sed "\|^$B\$|,\|^$E\$|d" "$F"
	cat <<EOF
$B
--use-angle=vulkan
--use-vulkan
--ignore-gpu-blocklist
--disable-angle-features=supportsExtendedDynamicState
--enable-angle-features=disableFlippingBlitWithCommand
--avoid_stencil_buffers
--force-gpu-mem-available-mb=384
--force-gpu-mem-discardable-limit-mb=64
--gpu-rasterization-msaa-sample-count=0
--mse-video-buffer-size-limit-mb=40
--enable-features=Vulkan,VulkanFromANGLE,DefaultANGLEVulkan,VaapiVideoDecoder,AcceleratedVideoDecoder,AcceleratedVideoDecodeLinuxGL,AcceleratedVideoDecodeLinuxZeroCopyGL,VaapiIgnoreDriverChecks
--render-node-override=/dev/null
--load-extension=/run/host/usr/local/share/quest1/chromium-hwvideo
$E
EOF
} > "$F.new"
chown 1000:1000 "$F.new"
mv -f "$F.new" "$F"

# Chromium's Memory Saver on, at its "maximum" savings: tabs left alone for a while are discarded (they load again
# when shown) rather than kept in memory, the headset's 4 GB being shared with Steam and SteamVR. A recommended
# policy, so the user can still change it in Chromium's settings. The Flatpak reads policies from its
# org.chromium.Chromium.Policy extension point; an unmanaged extension in /var/lib/flatpak/extension is merged in
# (checked in chrome://settings: high_efficiency_mode state 2, aggressiveness 2, "recommended" by policy).
P=/var/lib/flatpak/extension/org.chromium.Chromium.Policy.quest1/aarch64/1/policies/recommended
install -d "$P"
printf '{\n  "HighEfficiencyModeEnabled": true,\n  "MemorySaverModeSavings": 2\n}\n' > "$P/quest1-memory.json.new"
mv -f "$P/quest1-memory.json.new" "$P/quest1-memory.json"
