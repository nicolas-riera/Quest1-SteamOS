"""Native unit tests (C/C++ programs that exit 0 when every check passes), built with the host's compiler and run from
Python, so that `python3 -m pytest` is the one command for all of them. A new native test is one line in NATIVE.

Skipped when the PC has no compiler, or when the source is not in this checkout (a test that comes with a pending
change). Each program must use only the standard library of its language: no SDK, no headset."""
import os
import sys
import subprocess

import pytest

from conftest import ROOT, find_compiler

# (source relative to the repository root, language, extra compiler flags)
NATIVE = [
    # at three optimisation levels, as CI ran it before: the model must hold under -ffast-math too
    ("src/steamvr-quest1/test_lens_model.cpp", "c++", ["-std=c++11", "-O0"]),
    ("src/steamvr-quest1/test_lens_model.cpp", "c++", ["-std=c++11", "-O2"]),
    ("src/steamvr-quest1/test_lens_model.cpp", "c++", ["-std=c++11", "-O3", "-ffast-math"]),
    ("src/steamvr-quest1/test_chaperone_show.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/q1desktop/test_pointer_still.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/q1desktop/test_phys_pointer.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/encore/test_model.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/encore/test_art.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/questgames/test/even_pace_test.cpp", "c++", ["-std=gnu++20", "-O2", "-Isrc/questgames/files/src"]),
    ("src/questgames/test/test_perf.cpp", "c++", ["-std=gnu++17", "-O2", "-pthread", "-Isrc/questgames/files/src"]),
    ("src/steamvr-quest1/test_chaperone_anchor.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/steamvr-quest1/test_floor_height.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/steamvr-quest1/test_stereo_sgm.cpp", "c++", ["-std=gnu++17", "-O2"]),
    ("src/steamvr-quest1/test_stereo_dense.cpp", "c++", ["-std=gnu++17", "-O2"]),
    ("src/steamvr-quest1/test_camera_views.cpp", "c++", ["-std=gnu++17", "-O2"]),
    ("src/steamvr-quest1/test_membrane.cpp", "c++", ["-std=gnu++17", "-O2"]),
    ("src/vaapi/test_vp9.c", "c", ["-std=gnu11", "-O2"]),
    ("src/camtap/test_camera_surface.cpp", "c++", ["-std=gnu++17", "-O2"]),
    ("src/steamvr-quest1/test_roomview_mesh.cpp", "c++", ["-std=gnu++17", "-O2"]),
    ("src/camtap/test_roomview_gpu.cpp", "c++", ["-std=gnu++17", "-O2", "-ldl"] if os.name != "nt" else ["-std=gnu++17"]),
    ("src/camtap/test_roomview_sync.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/camtap/test_roomview_seen.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/camtap/test_roomview_show.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/camtap/test_roomview_dark.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/camtap/test_roomview_keep.cpp", "c++", ["-std=c++17", "-O2", "-pthread"]),
    ("src/gamescopeid/test_config_site.c", "c", ["-std=gnu11"]),
    ("src/memtrim/test_holder_code.c", "c", ["-std=gnu11"]),
    ("src/memtrim/test_fewprocs.c", "c", ["-std=gnu11"]),
    ("src/memtrim/test_glchoice.c", "c", ["-std=gnu11"]),
    ("src/memtrim/test_zerostream.c", "c", ["-std=gnu11", "-Wl,-z,relro,-z,now"]),
    ("src/smblinks/test_smblinks.c", "c", ["-std=gnu11", "-ldl"]),
    ("src/q1led/test_q1led_conf.c", "c", ["-std=gnu11", "-lm"]),
    ("src/steamhold/test_steamhold.c", "c", ["-std=gnu11", "-pthread", "-ldl"]),
    ("src/btsdpmtu/test_sdpmtu.c", "c", ["-std=gnu11"]),
    ("src/btsdpmtu/test_hid_output.c", "c", ["-std=gnu11", "-ldl"]),
    ("src/camtap/test_camtap_pick.c", "c", ["-std=gnu11", "-lm"]),
    ("src/rpspectator/test_wrap_list.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_decode_said.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_late_start.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_own_pace.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_stream_pace.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_pad_rumble.c", "c", ["-std=gnu11", "-lm"]),
    ("src/v4l2shim/test_late_frame.c", "c", ["-std=gnu11"]),
    ("src/q1denoise/test_denoise.c", "c", ["-std=gnu11", "-lm"]),
    ("src/v4l2shim/test_pose_lead.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_head_line.c", "c", ["-std=gnu11", "-lm"]),
    ("src/v4l2shim/test_encode_clock.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_gate_pool.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_recv_batch.c", "c", ["-std=gnu11", "-D_GNU_SOURCE", "-pthread"]),
    ("src/v4l2shim/test_dead_link.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_strips.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_vrlink_tick.c", "c", ["-std=gnu11"]),
    ("src/v4l2shim/test_vrlink_role.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_q1jedi.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_q1touchplus.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_q1ctlpick.c", "c", ["-std=gnu11"]),
    ("src/steamvr-quest1/test_controller_kind.cpp", "c++", ["-std=c++17"]),
    ("src/v4l2shim/test_vrlink_caps.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_keep_view.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_appcopy.c", "c", ["-std=gnu11", "-lm"]),
    ("src/vklayer-steamvr/test_appring.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_walls.c", "c", ["-std=gnu11", "-lm"]),
    ("src/vklayer-steamvr/test_ctrls_fit.c", "c", ["-std=gnu11", "-O2", "-lm"]),
    ("src/vklayer-steamvr/test_lazy_ring.c", "c", ["-std=gnu11", "-pthread", "-ldl"]),
    ("src/steamvr-quest1/test_ctrl_pose.c", "c", ["-std=gnu11", "-O2", "-pthread", "-lm"]),
    ("src/vklayer-steamvr/test_hud_rect.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_backdrop.c", "c", ["-std=gnu11", "-lm"]),
    ("src/vklayer-steamvr/test_screen_light.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_eyerect.c", "c", ["-std=gnu11", "-lm"]),
    ("src/vklayer-steamvr/test_registry.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_steamrt.c", "c", ["-std=gnu11"]),
    ("src/steamgames/test_games_pace.c", "c", ["-std=gnu11", "-lm"]),
    ("src/steamgames/test_games_focus.c", "c", ["-std=gnu11"]),
    ("src/steamgames/test_games_vr.c", "c", ["-std=gnu11", "-pthread"]),
    ("src/steamgames/test_games_waitv.c", "c", ["-std=gnu11", "-O2", "-pthread"]),
    ("src/steamgames/test_sndsim.c", "c", ["-std=gnu11"]),
    ("src/steamgames/test_games_pe.c", "c", ["-std=gnu11"]),
    ("src/steamgames/test_games_sdl.c", "c", ["-std=gnu11", "-ldl"]),
    ("src/vklayer-steamvr/test_bc.c", "c", ["-std=gnu11", "-O2"]),
    ("src/vklayer-steamvr/test_blackhold.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_repeat.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_import_twin.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_single.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_names.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_pose_mems.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_logcap.c", "c", ["-std=gnu11"]),
    ("src/q1pairing/test_q1hidl.c", "c", ["-std=gnu11"]),
    ("src/q1pairing/test_pair_trigger.cpp", "c++", ["-std=c++17"]),
    ("src/q1pairing/test_pair_list.cpp", "c++", ["-std=c++17"]),
    ("src/q1wmr/test_q1wmr.cpp", "c++", ["-std=c++17"]),
    ("src/q1sense/test_q1sense.cpp", "c++", ["-std=c++17"]),
    ("src/q1track/test_q1wmrhal.c", "c", ["-std=gnu11", "-lm"]),
    ("src/q1track/test_q1_stick.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_settle.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_room_head.c", "c", ["-std=gnu11", "-lm"]),
    ("src/q1track/test_q1hands_wake.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_q1hands_asked.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_q1hands_tracked.c", "c", ["-std=gnu11"]),
    ("src/ovrstub/test_ovr_power.c", "c", ["-std=gnu11"]),
    ("src/ovrstub/test_ovr_announce.c", "c", ["-std=gnu11"]),
    ("src/q1track/test_q1wmrhal_wait.c", "c", ["-std=gnu11", "-lm"]),
    ("src/q1track/test_q1engines_expo.c", "c", ["-std=gnu11", "-lm"]),
    ("src/vklayer-steamvr/test_gpu_ring.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_strips.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_page_ring.c", "c", ["-std=gnu11"]),
    ("src/hangwatch/test_hangwatch.c", "c", ["-std=gnu11"]),
    ("src/memguard/test_webtrim.c", "c", ["-std=gnu11"]),
    ("src/memguard/test_hoard.c", "c", ["-std=gnu11"]),
    ("src/memguard/test_menuhold.c", "c", ["-std=gnu11"]),
    ("src/fextls/test_fextls_threads.c", "c", ["-std=gnu11", "-pthread", "-ldl"]),
    ("src/fextls/test_fextls_stubs.c", "c", ["-std=gnu11", "-pthread", "-ldl"]),
    ("src/fextls/test_fextls_block.c", "c", ["-std=gnu11", "-pthread", "-ldl"]),
    ("src/q1perfhud/test_launch_watch.cpp", "c++", ["-std=c++17"]),
    ("src/q1perfhud/test_frame_gpu.cpp", "c++", ["-std=c++17"]),
    ("src/q1perfhud/test_mango_msg.cpp", "c++", ["-std=c++17"]),
    ("src/q1desktop/test_app_frames.cpp", "c++", ["-std=c++17"]),
    ("src/q1desktop/test_hud_over.cpp", "c++", ["-std=c++17", "-O1", "-ldl"] if os.name != "nt" else ["-std=c++17"]),
    ("src/q1perfhud/test_on_window.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_wmr_mode.cpp", "c++", ["-std=c++17"]),
    ("src/xr-ahead/test_place.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_hand_hold.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_hand_device.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_hand_scroll.cpp", "c++", ["-std=c++17", "-O2"]),
    ("src/steamvr-quest1/test_wmr_pose.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_wmr_leds.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_wmr_track.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_wmr_vtouch.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_wmr_pad.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_wmr_touchleds.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_hand_draw.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_quest_game.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_menus_seen.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_dash_close.cpp", "c++", ["-std=c++17"]),
    ("src/steamvr-quest1/test_rate_choice.cpp", "c++", ["-std=c++17"]),
    ("src/vklayer-steamvr/test_damage.c", "c", ["-std=gnu11"]),
    ("tools/headset-dev/test_wmrrec.c", "c", ["-std=gnu11", "-pthread"]),
    ("src/monado/src/xrt/compositor/main/test_spect_map.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_spect_pace.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_spect_page.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_spect_cache.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_spect_gpu.c", "c", ["-std=gnu11", "-lm", "-ldl"] if os.name != "nt" else ["-std=gnu11"]),
    ("src/v4l2shim/test_spect_client.c", "c", ["-std=gnu11", "-lpthread"]),
    ("src/v4l2shim/test_spect_encode.c", "c", ["-std=gnu11", "-lpthread", "-ldl"]),
    ("src/vklayer-steamvr/test_page_hud.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_webcopy.c", "c", ["-std=gnu11", "-O2"]),
    ("src/monado/src/xrt/compositor/main/test_warp_edge.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_warp_jump.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_cpu_floor.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_frame_queue.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_frame_hold.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_tick_lead.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_warp_cover.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_page.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_warp_soa.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_warp_split.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_picture.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_ctrls.c", "c", ["-std=gnu11", "-O2", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_pose_age.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_refresh.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_tone.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_black_lift.c", "c", ["-std=gnu11", "-lm"]),
    ("src/monado/src/xrt/compositor/main/test_splash_fade.c", "c", ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_lift_shaders.c", "c", ["-std=gnu11", "-lm", "-ldl"] if os.name != "nt" else ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_page_join.c", "c", ["-std=gnu11", "-lm", "-ldl"] if os.name != "nt" else ["-std=gnu11"]),
    ("src/monado/src/xrt/compositor/main/test_edge_fill.c", "c", ["-std=gnu11", "-lm", "-ldl"] if os.name != "nt" else ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_key_shaders.c", "c", ["-std=gnu11", "-lm", "-ldl"] if os.name != "nt" else ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_sameupdate.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_readback_direct.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_layouts.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_sets.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_layoutbind.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_vblank_phase.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_rate.c", "c", ["-std=gnu11", "-lm"]),
    ("src/vklayer-steamvr/test_rate_lock.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_picture_size.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_app_done.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_app_order.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_twin.c", "c", ["-std=gnu11"]),
    ("src/vklayer-steamvr/test_veil.c", "c", ["-std=gnu11", "-lm"]),
    ("src/texhold/test_shared_objects.c", "c", ["-std=gnu11"]),
    ("src/texhold/test_release_turn.c", "c", ["-std=gnu11", "-pthread"]),
    ("src/vk13/test/test_spirv.c", "c", ["-std=gnu11", "-O1"]),
]

# Tests of code that relies on POSIX behaviour Windows' C runtime lacks, skipped there (they run on Linux and macOS).
POSIX_ONLY = {
    "src/q1desktop/test_app_frames.cpp": "app_frames.h shares its page with mmap",
    "src/steamvr-quest1/test_menus_seen.cpp": "signals to other processes (kill, SIGCONT), and O_NOFOLLOW",
    "src/questgames/test/test_perf.cpp": "it uses posix_spawn, mmap and sockets",
    # mkdtemp(); left out of NATIVE on Windows until 2026-12-24, which test_components took for a test nobody runs
    "src/steamvr-quest1/test_quest_game.cpp": "it makes its files in a mkdtemp() folder",
    "src/vklayer-steamvr/test_rate_lock.c": "the two sides share a page with mmap",
    "src/vklayer-steamvr/test_steamrt.c": "it makes its files in a mkdtemp() folder",
    "src/steamgames/test_games_vr.c": "the interfaces' tables are made writable with mprotect",
    # rename() over an existing file, line-buffered stdio (_IOLBF is full buffering on Windows), mkdtemp()
    "src/vklayer-steamvr/test_logcap.c": "the log cap renames over the older copy, POSIX rename semantics",
    # q1wmr_shm_map.h maps the shared memory (sys/mman.h)
    "src/q1wmr/test_q1wmr.cpp": "q1wmrd's shared memory is mapped with mmap",
    # threads, mmap(), mkdtemp()
    "tools/headset-dev/test_wmrrec.c": "the recorder maps the shared memory it records",
    # a socket pair and threads
    "src/v4l2shim/test_recv_batch.c": "the datagrams go through a Unix socket pair",
    # mkdtemp(), utime()
    "src/camtap/test_roomview_seen.cpp": "the flag files are made in a mkdtemp() folder",
    # O_CLOEXEC, mkdir() with a mode, mkdtemp()
    "src/monado/src/xrt/compositor/main/test_spect_cache.c": "the file is made in a mkdtemp() folder",
    "src/monado/src/xrt/compositor/main/test_cpu_floor.c": "the floor is written to Linux's cpufreq sysfs files",
}

# Tests of code that calls Linux-only functions, skipped on Windows and macOS.
LINUX_ONLY = {
    "src/memguard/test_hoard.c": "it uses mkdtemp",
    "src/memtrim/test_zerostream.c": "link.h and MADV_REMOVE",
    "src/memguard/test_menuhold.c": "process_vm_readv and /proc/PID/pagemap",
    "src/steamgames/test_games_waitv.c": "futexes",
    "src/steamgames/test_games_pe.c": "/proc/self/maps, and pread64 as a system call",
    "src/steamgames/test_games_sdl.c": "dladdr, and SDL by its Linux names",
    # SOCK_SEQPACKET with SOCK_CLOEXEC, MSG_CMSG_CLOEXEC, memfd_create()
    "src/v4l2shim/test_spect_encode.c": "it includes quest1_v4l2.c whole, V4L2 and epoll",
    "src/v4l2shim/test_spect_client.c": "the two sides talk over a sequenced-packet socket pair",
    # SO_DOMAIN, SOCK_NONBLOCK; it includes quest1_sdpmtu.c whole
    "src/btsdpmtu/test_hid_output.c": "it replaces glibc's writev in bluetoothd",
    # futexes
    "src/q1track/test_q1hands_wake.c": "the hands' samples are announced with a futex",
    "src/smblinks/test_smblinks.c": "it replaces glibc's fstatat",
    # gettid() (glibc; macOS has none: the macOS CI job failed to build it, 2026-12-21), mmap(), stat(): it includes
    # q1wmrhal.c whole
    "src/q1track/test_q1wmrhal_wait.c": "q1wmrhal names its threads' ids with gettid() and maps shared memory",
    # steamhold.c walks the loaded libraries with link.h, and the test reads /proc/self/maps (macOS has neither: its CI job
    # failed to build it, 2026-12-22)
    "src/steamhold/test_steamhold.c": "link.h and /proc/self/maps",
    # it includes quest1_compat_ring.c whole: a thread named by itself, program_invocation_short_name, and hooks of ioctl and mmap
    "src/vklayer-steamvr/test_lazy_ring.c": "the upload ring is the headset's kernel's",
    # it includes q1led.c whole: pipe2(), st_mtim, grp.h
    "src/memtrim/test_glchoice.c": "setenv(), strchrnul(): the environment of Steam's programs is Linux's",
    "src/q1led/test_q1led_conf.c": "the LED's program is Linux's",
    # gettid(), tgkill(), mmap(), link.h
    "src/fextls/test_fextls_threads.c": "the FEX thread record uses gettid and /proc/self/maps",
    "src/fextls/test_fextls_stubs.c": "it includes quest1_fextls.c whole",
    "src/fextls/test_fextls_block.c": "it includes quest1_fextls.c whole",
}


@pytest.mark.parametrize("source,lang,flags", NATIVE, ids=["%s %s" % (n[0], " ".join(n[2])) for n in NATIVE])
def test_native(source, lang, flags, tmp_path):
    path = os.path.join(ROOT, *source.split("/"))
    if not os.path.exists(path):
        pytest.skip("%s is not in this checkout" % source)
    if os.name == "nt" and source in POSIX_ONLY:
        pytest.skip("needs POSIX: " + POSIX_ONLY[source])
    if not sys.platform.startswith("linux") and source in LINUX_ONLY:
        pytest.skip("needs Linux: " + LINUX_ONLY[source])
    cc = find_compiler(lang)
    if not cc:
        pytest.skip("no %s compiler on this PC" % lang.upper())
    exe = tmp_path / ("t.exe" if os.name == "nt" else "t")
    # libraries after the source: with --as-needed (Ubuntu's default) a -lm before it links nothing
    libs = [f for f in flags if f.startswith("-l")]
    b = subprocess.run([cc, "-O2", *[f for f in flags if not f.startswith("-l")], "-I", os.path.dirname(path), "-o",
                        str(exe), path, *libs], capture_output=True, text=True)
    assert b.returncode == 0, b.stderr
    env = None
    if source in ("src/camtap/test_roomview_gpu.cpp", "src/q1desktop/test_hud_over.cpp", "src/vklayer-steamvr/test_key_shaders.c", "src/monado/src/xrt/compositor/main/test_lift_shaders.c",
                  "src/monado/src/xrt/compositor/main/test_page_join.c", "src/monado/src/xrt/compositor/main/test_edge_fill.c", "src/monado/src/xrt/compositor/main/test_spect_gpu.c"):
        # an OS with a Vulkan loader may expose a hardware ICD that cannot run the offscreen test (the RTX 4070
        # here failed vkWaitForFences with VK_ERROR_INITIALIZATION_FAILED): use Mesa's software Vulkan when the
        # host installs it, unless the caller picked an ICD (the test says "skipped" when there is none)
        env = dict(os.environ)
        if not env.get("VK_ICD_FILENAMES") and not env.get("VK_DRIVER_FILES"):
            lvp = "/usr/share/vulkan/icd.d/lvp_icd.json"
            if os.path.exists(lvp):
                env["VK_ICD_FILENAMES"] = lvp
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=300, env=env)
    assert r.returncode == 0, r.stdout + r.stderr
