"""The component manifest: every part of the repository, and how far a PC can check it without the headset.

Each component says which files it owns and, at each level, how it is checked:
  build   how it compiles on a PC: "host" (the C library and Linux headers only, checked by tests/test_components.py
          with the host's compiler), "sdk" (also the public OpenVR / OpenXR / Vulkan headers, checked when
          Q1_SDK_DIR points at them; CI clones them), "holo" (needs a Holo or Android root: libhybris, bionic, Qt,
          PipeWire, ...; checked by prebuilt.yml only), None (nothing to build: scripts, data).
  entries the files compiled (with build "host"/"sdk"), each with the flags build-native.sh or the build.sh gives it.
  tests   the unit tests that check it (paths relative to the root; a native test is also listed in
          tests/test_native.py). Empty: no unit test yet, the gap `python3 tests/components.py` reports.
  headset what only the headset can check, in one line (shown in the gap report; the measurement of AGENTS.md
          section 6 is still required for every change).

A new component is one entry here: tests/test_components.py fails while a file of src/, installer/, device/ or
app/ belongs to no component. Plain Python (no TOML): Python 3.9 has no tomllib.
"""

import os

C = "c"
CXX = "c++"

COMPONENTS = {
    # --- installer and app: Python and Go on the PC, fully testable off the headset ---------------------------
    "installer-agent": dict(owns=["installer/agent.py", "installer/remote.py", "installer/micro-init",
                                  "installer/test_agent_led.py"], build=None,
                            tests=["installer/test_agent_led.py", "tests/test_agent.py"],
                            headset="the micro Linux, the LED, the USB network"),
    "installer-blocks": dict(owns=["installer/blocks.py"], build=None, tests=["tests/test_installer_blocks.py"],
                             headset="a backup, a restore and the return to stock (docs/app.md)"),
    "installer-parts": dict(owns=["installer/parts.py", "installer/ext4read.py", "installer/btrfsread.py",
                                  "installer/frame_ota.py", "installer/payload.py", "installer/treecopy.py", "installer/q1net.py",
                                  "installer/sources.json", "installer/meta-exclude.txt", "installer/slim.txt"], build=None,
                            tests=["tests/test_installer_parts.py", "tests/test_q1net.py"],
                            headset="an installed system that boots"),
    "linux-x86": dict(owns=["installer/linux_x86.py", "installer/linux-x86.json", "device/holo-linux-x86.sh", "tools/linux-x86/"], build=None,
                      tests=["tests/test_linux_x86.py"], headset="a Linux game made for PCs, started from Steam (docs/linux-x86.md)"),
    "vm": dict(owns=["tools/vm/"], build=None, tests=["tests/test_vm.py"], headset=None),
    "headset-languages": dict(owns=["src/q1lang/"], build=None, tests=["tests/test_headset_languages.py"],
                              headset="the settings page, the quick menu and the microphones' names in another language"),
    "installer-update": dict(owns=["installer/update.py", "installer/sysroot.py", "installer/bootimg.py", "installer/gpt.py", "initrd/rootsel.sh",
                                   "device/holo-update.sh"], build=None,
                             tests=["tests/test_update.py", "tests/test_update_steam.py", "tests/test_gpt.py"],
                             headset="an update from one release to the next, a version that does not start, the boot partitions"),
    "app": dict(owns=["app/"], build="cargo", tests=[], headset="an installation, a backup and a restore, on a real Quest 1"),
    # --- native code: the driver, the layer, Monado ------------------------------------------------------------
    "steamvr-driver": dict(owns=["src/steamvr-quest1/"], build="sdk", lang=CXX,
                           entries=[("src/steamvr-quest1/driver_quest1.cpp", ["-std=c++17"]),
                                    ("src/steamvr-quest1/vrdash.cpp", ["-std=c++17"])],
                           tests=["src/steamvr-quest1/test_lens_model.cpp", "tests/test_battery_poller.py", "tests/test_input_profiles.py",
                                  "src/steamvr-quest1/test_chaperone_show.cpp",
                                  "src/steamvr-quest1/test_chaperone_anchor.cpp",
                                  "src/steamvr-quest1/test_floor_height.cpp",
                                  "src/steamvr-quest1/test_stereo_sgm.cpp", "src/steamvr-quest1/test_ctrl_pose.c",
                                  "src/steamvr-quest1/test_stereo_dense.cpp",
                                  "src/steamvr-quest1/test_camera_views.cpp", "src/steamvr-quest1/test_membrane.cpp",
                                 "src/steamvr-quest1/test_quest_game.cpp", "src/steamvr-quest1/test_menus_seen.cpp", "src/steamvr-quest1/test_dash_close.cpp",
                                  "src/steamvr-quest1/test_roomview_mesh.cpp", "src/steamvr-quest1/test_wmr_mode.cpp",
                                  "src/steamvr-quest1/test_hand_hold.cpp", "src/steamvr-quest1/test_hand_device.cpp",
                                  "src/steamvr-quest1/test_hand_scroll.cpp",
                                  "src/steamvr-quest1/test_wmr_pose.cpp", "src/steamvr-quest1/test_wmr_leds.cpp",
                                  "src/steamvr-quest1/test_wmr_track.cpp", "src/steamvr-quest1/test_wmr_vtouch.cpp",
                                  "src/steamvr-quest1/test_wmr_pad.cpp", "src/steamvr-quest1/test_wmr_touchleds.cpp",
                                  "src/steamvr-quest1/test_hand_draw.cpp",
                                  "src/steamvr-quest1/test_controller_kind.cpp", "src/steamvr-quest1/test_rate_choice.cpp",
                                  "tests/test_settings_page.py",
                                  "tests/test_mkwmrmodel.py", "tests/test_statusmesh.py", "tests/test_mkrendermodel.py"],
                           headset="tracking, display timing, the lens placement"),
    "vulkan-layer": dict(owns=["src/vklayer-steamvr/"], build="sdk", lang=C,
                         entries=[("src/vklayer-steamvr/quest1_compat.c",
                                   ["-std=gnu11", "-Isrc/monado/src/xrt/compositor/main",
                                    "-Isrc/monado/src/xrt/compositor/main/msm"]),
                                  ("src/vklayer-steamvr/quest1_vkredirect.c", ["-std=gnu11"]),
                                  ("src/vklayer-steamvr/quest1_android.c", ["-std=gnu11"]),
                                  ("src/vklayer-steamvr/quest1_android_hal.c", ["-std=gnu11"]),
                                  ("src/vklayer-steamvr/test_share.c", ["-std=gnu11"])],
                         tests=["tests/test_android_layer.py", "tests/test_vkredirect_container.py", "tests/test_vulkan_fences.py", "tests/test_layer_indices.py", "tests/test_layer_syncfd.py", "tests/test_layer_times.py", "tests/test_layer_merged_updates.py", "tests/test_layer_tables.py", "tests/test_layer_resets.py", "tests/test_app_picture.py", "tests/test_web_copy.py", "src/vklayer-steamvr/test_webcopy.c", "src/vklayer-steamvr/test_appcopy.c", "src/vklayer-steamvr/test_appring.c", "src/vklayer-steamvr/test_walls.c", "src/vklayer-steamvr/test_ctrls_fit.c", "src/vklayer-steamvr/test_lazy_ring.c", "src/vklayer-steamvr/test_keep_view.c", "src/vklayer-steamvr/test_key_shaders.c",
                                "src/vklayer-steamvr/test_hud_rect.c", "src/vklayer-steamvr/test_backdrop.c", "src/vklayer-steamvr/test_screen_light.c", "src/vklayer-steamvr/test_eyerect.c", "src/vklayer-steamvr/test_page_hud.c",
                                "src/vklayer-steamvr/test_registry.c", "src/vklayer-steamvr/test_repeat.c",
                                "src/vklayer-steamvr/test_steamrt.c", "src/vklayer-steamvr/test_bc.c",
                                "src/vklayer-steamvr/test_blackhold.c",
                                "src/vklayer-steamvr/test_import_twin.c", "src/vklayer-steamvr/test_single.c", "src/vklayer-steamvr/test_names.c", "src/vklayer-steamvr/test_pose_mems.c", "src/vklayer-steamvr/test_logcap.c",
                                "src/vklayer-steamvr/test_gpu_ring.c", "src/vklayer-steamvr/test_strips.c", "src/vklayer-steamvr/test_page_ring.c", "src/vklayer-steamvr/test_sameupdate.c",
                                "src/vklayer-steamvr/test_readback_direct.c",
                                "src/vklayer-steamvr/test_layouts.c", "src/vklayer-steamvr/test_sets.c", "src/vklayer-steamvr/test_layoutbind.c", "src/vklayer-steamvr/test_vblank_phase.c", "src/vklayer-steamvr/test_rate.c", "src/vklayer-steamvr/test_rate_lock.c", "src/vklayer-steamvr/test_app_done.c", "src/vklayer-steamvr/test_app_order.c", "src/vklayer-steamvr/test_twin.c", "src/vklayer-steamvr/test_picture_size.c",
                                "tests/test_layer_bounds.py", "tests/test_layer_macros.py", "tests/test_boot_investigations.py",
                                "tests/test_vulkan_submit.py", "tests/test_unused_picture.py", "tests/test_vkshim_exports.py"],
                         headset="vrcompositor's frames, fps, picture placement"),
    "vk13": dict(owns=["src/vk13/"], build="sdk", lang=C,
                 entries=[("src/vk13/vk13.c", ["-std=gnu11"]), ("src/vk13/test/hide11.c", ["-std=gnu11"]),
                          ("src/vk13/test/vk13test.c", ["-std=gnu11"])],
                 tests=["src/vk13/test/test_spirv.c", "tests/test_vk13.py"],
                 headset="whether Qualcomm's driver takes what the layer gives it, and which of its hidden extensions work"),
    "monado": dict(owns=["src/monado/"], build="holo",
                   tests=["src/monado/src/xrt/compositor/main/test_spect_map.c", "src/monado/src/xrt/compositor/main/test_spect_pace.c",
                          "src/monado/src/xrt/compositor/main/test_spect_page.c", "src/monado/src/xrt/compositor/main/test_spect_cache.c", "src/monado/src/xrt/compositor/main/test_spect_gpu.c",
                          "tests/test_spect_proto.py", "src/monado/src/xrt/compositor/main/test_warp_edge.c",
                          "src/monado/src/xrt/compositor/main/test_warp_jump.c",
                          "src/monado/src/xrt/compositor/main/test_cpu_floor.c",
                          "src/monado/src/xrt/compositor/main/test_frame_queue.c", "src/monado/src/xrt/compositor/main/test_frame_hold.c", "src/monado/src/xrt/compositor/main/test_tick_lead.c", "src/monado/src/xrt/compositor/main/test_warp_cover.c",
                          "src/monado/src/xrt/compositor/main/test_page.c", "src/monado/src/xrt/compositor/main/test_warp_soa.c", "src/monado/src/xrt/compositor/main/test_warp_split.c", "src/monado/src/xrt/compositor/main/test_picture.c", "src/monado/src/xrt/compositor/main/test_ctrls.c",
                          "src/monado/src/xrt/compositor/main/test_pose_age.c", "src/monado/src/xrt/compositor/main/test_refresh.c", "src/monado/src/xrt/compositor/main/test_tone.c",
                          "src/monado/src/xrt/compositor/main/test_black_lift.c", "src/monado/src/xrt/compositor/main/test_splash_fade.c",
                          "src/monado/src/xrt/compositor/main/test_lift_shaders.c", "src/monado/src/xrt/compositor/main/test_page_join.c", "src/monado/src/xrt/compositor/main/test_edge_fill.c", "tests/test_warp_mesh.py", "tests/test_black_lift.py"],
                   headset="the warp, late commits, 72 Hz (Monado builds on the headset)"),
    "freedreno-mesa": dict(owns=["src/freedreno-mesa/", "device/holo-freedreno.sh"], build="holo",
                           tests=["tests/test_freedreno_kgsl.py"],
                           headset="Adreno 540 Freedreno OpenGL/GLES over /dev/kgsl-3d0, desktop and VR coexistence"),
    "q1track": dict(owns=["src/q1track/"], build="holo",
                    tests=["src/q1track/q1room_test.c", "src/q1track/test_q1wmrhal.c", "src/q1track/test_q1jedi.c", "src/q1track/test_q1touchplus.c", "src/q1track/test_q1ctlpick.c", "tests/test_pick_wait.py", "tests/test_vtouch_hal.py", "src/q1track/test_q1wmrhal_wait.c",
                           "src/q1track/test_q1engines_expo.c", "src/q1track/test_q1_stick.c",
                           "src/q1track/test_settle.c", "src/q1track/test_room_head.c", "src/q1track/test_q1hands_wake.c", "src/q1track/test_q1hands_asked.c", "src/q1track/test_q1hands_tracked.c",
                           "tests/test_bionic_symbols.py"],
                    headset="Meta's tracking service (bionic-linked)"),
    "v4l2shim": dict(owns=["src/v4l2shim/"], build="host", lang=C,
                     entries=[("src/v4l2shim/quest1_v4l2.c", ["-std=gnu11"]),
                              ("src/v4l2shim/quest1_streamdrm.c", ["-std=gnu11"]),
                              ("src/v4l2shim/quest1_vlcfix.c", ["-std=gnu11"])],
                     tests=["tests/test_encoder_forget.py", "src/v4l2shim/test_decode_said.c", "src/v4l2shim/test_late_start.c", "src/v4l2shim/test_own_pace.c",
                            "src/v4l2shim/test_stream_pace.c", "src/v4l2shim/test_pad_rumble.c", "src/v4l2shim/test_late_frame.c",
                            "src/v4l2shim/test_pose_lead.c", "src/v4l2shim/test_head_line.c", "src/v4l2shim/test_gate_pool.c",
                            "src/v4l2shim/test_vrlink_tick.c", "src/v4l2shim/test_vrlink_role.c",
                            "src/v4l2shim/test_vrlink_caps.c",
                            "src/v4l2shim/test_recv_batch.c", "src/v4l2shim/test_encode_clock.c", "src/v4l2shim/test_dead_link.c", "src/v4l2shim/test_strips.c",
                            "src/v4l2shim/test_spect_client.c", "src/v4l2shim/test_spect_encode.c",
                            "tests/test_decoder_cache.py", "tests/test_stream_icon.py",
                            "tests/test_stream_rumble.py"], headset="venus decoding, a Steam Link stream"),
    "camtap": dict(owns=["src/camtap/"], build="sdk", tests=["src/camtap/test_roomview_sync.cpp", "src/camtap/test_roomview_gpu.cpp",
                                                                     "src/camtap/test_camera_surface.cpp", "src/camtap/test_camtap_pick.c",
                                                                     "src/camtap/test_roomview_seen.cpp", "src/camtap/test_roomview_show.cpp", "src/camtap/test_roomview_dark.cpp", "src/camtap/test_roomview_keep.cpp"], headset="the passthrough cameras"),
    "qbridge": dict(owns=["src/qbridge/"], build="holo", tests=[], headset="Android's OpenXR runtime"),
    "vaapi": dict(owns=["src/vaapi/"], build="holo", tests=["src/vaapi/test_vp9.c", "tests/test_vaapi.py"], headset="hardware video decode"),
    "xscreen": dict(owns=["src/xscreen/"], build="sdk", tests=[], headset="the desktop screen in VR"),
    "q1handviz": dict(owns=["src/q1handviz/"], build="sdk", tests=[], headset="hand tracking"),
    "q1pairing": dict(owns=["src/q1pairing/"], build="sdk", tests=["tests/test_pairing_session.py", "src/q1pairing/test_pair_trigger.cpp", "src/q1pairing/test_pair_list.cpp"],
                      headset="controllers (never pair from a test)"),
    "q1-pair-hal": dict(owns=["src/q1pairing/q1pairhal.c", "src/q1pairing/q1hidl.h", "src/q1pairing/test_q1hidl.c"],
                        build="host", lang=C, entries=[("src/q1pairing/q1pairhal.c", ["-std=gnu11"])],
                        tests=["src/q1pairing/test_q1hidl.c"],
                        headset="the sensors HAL over hwbinder; pairing needs the user and a controller in pairing mode"),
    "q1wmr": dict(owns=["src/q1wmr/"], build="host", lang=CXX,
                  entries=[("src/q1wmr/q1wmrd.cpp", ["-std=c++17", "-pthread"])],
                  tests=["src/q1wmr/test_q1wmr.cpp", "tests/test_seqlocks.py"],
                  headset="a WMR controller paired over Bluetooth: its reports, calibration and orientation"),
    "q1sense": dict(owns=["src/q1sense/"], build=None, tests=["src/q1sense/test_q1sense.cpp", "tests/test_sensemodel.py"],
                    headset="PS VR2 Sense controllers (issue #80): q1wmrd and driver_quest1 with a pair"),
    "q1perfhud": dict(owns=["src/q1perfhud/"], build="sdk", tests=["src/q1perfhud/test_launch_watch.cpp", "src/q1perfhud/test_frame_gpu.cpp",
                                                                              "src/q1perfhud/test_mango_msg.cpp", "src/q1perfhud/test_on_window.cpp", "tests/test_mangoapp.py"],
                      headset="the HUD in VR; a game that fails to start leaves the dashboard"),
    "q1desktop": dict(owns=["src/q1desktop/"], build="sdk", tests=["src/q1desktop/test_app_frames.cpp", "src/q1desktop/test_hud_over.cpp", "src/q1desktop/test_pointer_still.cpp", "src/q1desktop/test_phys_pointer.cpp", "tests/test_app_icon.py", "tests/test_overlay_upload.py"],
                      headset="the desktop in VR; a mouse and a keyboard on the desktop and on an app"),
    "q1screencast": dict(owns=["src/q1screencast/"], build="holo", tests=[], headset="screen capture"),
    "ksysgpu": dict(owns=["src/ksysgpu/"], build="holo", tests=[], headset="KDE's system monitor"),
    "rpspectator": dict(owns=["src/rpspectator/"], build="holo", tests=["src/rpspectator/test_wrap_list.c"],
                        headset="the spectator window"),
    "vdectest": dict(owns=["src/vdectest/"], build="holo", tests=[], headset="it is itself a device test"),
    # small host-buildable tools and preloads
    "bionictls": dict(owns=["src/bionictls/"], build="host", lang=C,
                      entries=[("src/bionictls/bionictls.c", []), ("src/bionictls/bionicprops.c", [])],
                      tests=[], headset="libhybris"),
    "fextls": dict(owns=["src/fextls/"], build="holo", lang=C,
                   entries=[("src/fextls/quest1_fextls.c", ["-std=gnu11"])],
                   tests=["tests/test_fextls.py", "tests/test_fextls_audit.py", "src/fextls/test_fextls_threads.c", "src/fextls/test_fextls_stubs.c", "src/fextls/test_fextls_block.c"],
                   headset="FEX guest Vulkan reaching the Adreno driver"),
    "memtrim": dict(owns=["src/memtrim/"], build="host", lang=C,
                    entries=[("src/memtrim/quest1_memtrim.c", ["-std=gnu11"])],
                    tests=["src/memtrim/test_holder_code.c", "src/memtrim/test_fewprocs.c", "src/memtrim/test_glchoice.c", "src/memtrim/test_zerostream.c"],
                    headset="Steam's memory use"),
    "steam-games": dict(owns=["src/steamgames/"], build="host", lang=C,
                        entries=[("src/steamgames/quest1_games.c", ["-std=gnu11"]), ("src/steamgames/q1_sndsim.c", ["-std=gnu11"])],
                        tests=["tests/test_steam_games.py", "src/steamgames/test_games_vr.c", "src/steamgames/test_games_waitv.c", "src/steamgames/test_sndsim.c"],
                        headset="a game itself: its picture, its speed"),
    "smblinks": dict(owns=["src/smblinks/"], build="host", lang=C, entries=[("src/smblinks/smblinks.c", ["-std=gnu11"])],
                     tests=["src/smblinks/test_smblinks.c"], headset="nothing: tried against Samba on a PC (docs/pc-access.md)"),
    "q1pmclient": dict(owns=["src/q1pmclient/"], build="host", lang=C,
                       entries=[("src/q1pmclient/quest1_pmclient.c", ["-std=gnu11"])],
                       tests=["tests/test_boot_units.py"], headset="wlan0's time at boot (Meta's cnss-daemon)"),
    "btsdpmtu": dict(owns=["src/btsdpmtu/"], build="host", lang=C,
                     entries=[("src/btsdpmtu/quest1_sdpmtu.c", ["-std=gnu11"])],
                     tests=["src/btsdpmtu/test_sdpmtu.c", "src/btsdpmtu/test_hid_output.c"],
                     headset="pairing a WMR controller (it works without being turned off and on, and stays while Steam's "
                             "Bluetooth page looks for devices)"),
    "encore": dict(owns=["src/encore/"], build="holo", tests=["src/encore/test_model.cpp", "src/encore/test_art.cpp", "tests/test_encore.py", "tests/test_encore_apk.py", "tests/test_encore_api.py", "tests/test_quest_saves.py"],
                   headset="the window in the dashboard, Meta's sign-in page, a game's entry in Steam"),
    "xr-ahead": dict(owns=["src/xr-ahead/"], build="holo", tests=["src/xr-ahead/test_place.cpp", "tests/test_xr_ahead.py"],
                     headset="a Quest game's picture is drawn for the head at the time it is seen (tools/headset-dev)"),
    # a derivative of Venture under the GPL, fetched and built by its build.sh (src/questgames/NOTICE.md)
    "questgames": dict(owns=["src/questgames/"], build="holo", tests=["tests/test_encore.py", "tests/test_encore_apk.py", "tests/test_encore_a32.py", "tests/test_encore_inflate.py", "tests/test_encore_sets.py", "tests/test_quest_saves.py", "src/questgames/test/test_perf.cpp", "src/questgames/test/even_pace_test.cpp"],
                       headset="a game: picture, tracking, controllers, sound, memory"),
    "hangwatch": dict(owns=["src/hangwatch/"], build="host", lang=C,
                      entries=[("src/hangwatch/q1_hangwatch.c", ["-std=gnu11"])],
                      tests=["src/hangwatch/test_hangwatch.c", "tests/test_hangwatch.py"],
                      headset="its lines in the kernel log: a thread that spins in real time, one that hangs"),
    "memguard": dict(owns=["src/memguard/"], build="host", lang=C,
                     entries=[("src/memguard/q1_memguard.c", ["-std=gnu11"])],
                     tests=["tests/test_memguard.py", "src/memguard/test_webtrim.c", "src/memguard/test_hoard.c", "src/memguard/test_menuhold.c"],
                     headset="memory pressure; the web UIs' limit while the dashboard is hidden"),
    "q1denoise": dict(owns=["src/q1denoise/"], build="host", lang=C,
                      entries=[("src/q1denoise/quest1_denoise.c", ["-std=gnu11"])], tests=["src/q1denoise/test_denoise.c"],
                      headset="the microphone (ask before any sound)"),
    "q1led": dict(owns=["src/q1led/"], build="host", lang=C, entries=[("src/q1led/q1led.c", ["-std=gnu11"])],
                  tests=["src/q1led/test_q1led_conf.c", "tests/test_led_boot.py", "tests/test_led_bye.py"],
                  headset="the LED's colours"),
    "q1black": dict(owns=["src/q1black/"], build="host", lang=C,
                    entries=[("src/q1black/q1black.c", ["-Isrc/monado/src/xrt/compositor/main/msm"])],
                    tests=[], headset="the panels (burn-in rules)"),
    "q1splash": dict(owns=["src/q1splash/"], build="host", lang=C,
                     entries=[("src/q1splash/q1splash.c", ["-Isrc/monado/src/xrt/compositor/main/msm"]),
                              ("src/q1splash/q1logo.c", ["-Isrc/monado/src/xrt/compositor/main/msm"])],
                     tests=["tests/test_boot_units.py", "tests/test_boot_investigations.py"], headset="the boot splash"),
    "q1grid": dict(owns=["src/q1grid/"], build="host", lang=C,
                   entries=[("src/q1grid/q1grid.c", ["-Isrc/monado/src/xrt/compositor/main/msm"])], tests=[],
                   headset="the lens grid on the panels"),
    "frameid": dict(owns=["src/frameid/"], build="host", lang=C, entries=[("src/frameid/frameid.c", [])],
                    tests=[], headset=None),
    "gamescopeid": dict(owns=["src/gamescopeid/"], build="host", lang=C,
                        entries=[("src/gamescopeid/gamescopeid.c", [])],
                        tests=["src/gamescopeid/test_config_site.c"],
                        headset="the quick menu's Performance tab with the installed Steam client"),
    "texhold": dict(owns=["src/texhold/"], build="host", lang=C, entries=[("src/texhold/texhold.c", ["-std=gnu11"])],
                    tests=["src/texhold/test_shared_objects.c", "src/texhold/test_release_turn.c"],
                    headset="a page of Steam's UI ended with the dashboard shown (kill -9 of a renderer), again and again; "
                            "tools/headset-dev/ovloop.cpp, three at once"),
    "steamhold": dict(owns=["src/steamhold/"], build="host", lang=C, entries=[("src/steamhold/steamhold.c", ["-std=gnu11"])],
                      tests=["src/steamhold/test_steamhold.c"],
                      headset="Steam restarted again and again while SteamVR runs: vrserver stays the same process"),
    "ovrstub": dict(owns=["src/ovrstub/"], build="host", lang=C, entries=[("src/ovrstub/ovrstub.c", ["-std=gnu11"])],
                    tests=["src/ovrstub/test_ovr_power.c", "src/ovrstub/test_ovr_announce.c"], headset="binder"),
    "qcam": dict(owns=["src/qcam/"], build="host", lang=C, entries=[("src/qcam/qcam.c", ["-std=gnu11"])], tests=[],
                 headset="the cameras"),
    "sbimu": dict(owns=["src/sbimu/"], build="host", lang=C, entries=[("src/sbimu/sbimu.c", [])], tests=[],
                  headset="SyncBoss (never pair or update)"),
    "sbinput": dict(owns=["src/sbinput/"], build="host", lang=C, entries=[("src/sbinput/sbinput.c", [])], tests=[],
                    headset="SyncBoss input"),
    "device-tests": dict(owns=["src/lsetest/", "src/mdptest/"], build="host", lang=C,
                         entries=[("src/lsetest/lsetest.c", [])], tests=[],
                         headset="they are device tests themselves"),
    "q1qam": dict(owns=["src/q1qam/", "src/chromium-hwvideo/"], build=None, tests=["tests/test_q1qam_inject.py", "tests/test_q1qam_retry.py", "tests/test_q1qam_settings.py",
                                                                                   "tests/test_unworn_mute.py"], headset="Steam's UI"),
    # --- system setup and tools --------------------------------------------------------------------------------
    "device": dict(owns=["device/"], build=None, tests=["tests/test_battery_times.py", "tests/test_wifi_power.py", "tests/test_wifi_keys.py", "tests/test_wifi_watch.py", "tests/test_sleep.py", "tests/test_fan_bye.py", "tests/test_holo_audio.py", "tests/test_steam_update.py", "tests/test_steam_scale.py", "tests/test_mains.py", "tests/test_log_switch.py", "tests/test_shmclean.py", "tests/test_boot_network.py", "tests/test_boot_units.py", "tests/test_steamui_patch.py", "tests/test_desktop.py", "tests/test_pc_access.py", "tests/test_quest_saves.py"], headset="every script runs on the headset only"),
    "boot": dict(owns=["initrd/", "kernel/", "recon/"], build="holo", tests=["tests/test_charger_mode.py", "tests/test_usb_gadget.py", "tests/test_lse_emul.py", "tests/test_boot_units.py", "tests/test_boot_investigations.py", "tests/test_refresh_rate.py", "tests/test_vidc_buffers.py", "tests/test_wifi_wpa3.py", "tests/test_fex_kernel.py"],
                 headset="booting it (fastboot boot)"),
    "tools": dict(owns=["tools/"], build=None, tests=["tests/test_roomview_watch.py", "tests/test_vrsettings.py", "tests/test_panels.py", "tests/test_boot_investigations.py", "tests/test_camrec.py",
                                                      "tools/headset-dev/test_wmrrec.c", "tests/test_hzrates.py", "tests/test_fexstats.py", "tests/test_head_tools.py", "tests/test_lepton_prep.py", "tests/test_accept.py", "tests/test_soak.py"], headset=None),
    "q1view": dict(owns=["tools/q1view/"], build=None, tests=["tests/test_q1view.py"],
                   headset="the depth and pictures of a worn headset, and how the room looks in the viewer"),
    "pack-local": dict(owns=["tools/pack-local.py"], build=None, tests=["tests/test_pack_local.py"], headset=None),
    # the project's web page (issue #90)
    "site": dict(owns=["site/"], build=None, tests=["tests/test_site.py"], headset=None),
    "bootanim": dict(owns=["tools/bootanim/"], build=None, tests=["tests/test_bootanim.py"],
                     headset="the boot animation (q1splash)"),
    "image-turn": dict(owns=["tools/ci/image_turn.py"], build=None, tests=["tests/test_image_turn.py"],
                       headset="nothing (GitHub's runs)"),
    "releases": dict(owns=["tools/ci/releases.py", "tools/ci/discord.py", "tools/ci/prebuilt_plan.py", "tools/ci/next_version.sh",
                           "tools/ci/sources_check.py", "tools/ci/steamui_check.py", "tools/ci/winget.py"], build=None,
                     tests=["tests/test_releases.py", "tests/test_discord.py", "tests/test_winget.py", "tests/test_prebuilt_plan.py", "tests/test_steamui_check.py"], headset="nothing (GitHub's releases)"),
    "image-tests": dict(owns=["tools/ci/image_tests.py"], build=None, tests=["tests/test_image_tests.py"],
                        headset="the mounts, ldd, pacman and the container boot: on GitHub only (full-image.yml)"),
}

# Files at the root and folders that are not code (docs, the tests themselves, CI), never a component's.
NOT_CODE = ("docs/", "tests/", ".github/", "release/", "prebuilt/", "LICENSE", "README.md", "AGENTS.md", "CLAUDE.md",
            "GEMINI.md", "CONTRIBUTING.md", ".gitignore", ".gitattributes", "pytest.ini")
CHECKED = ("src/", "installer/", "device/", "app/", "tools/", "initrd/", "kernel/", "recon/")


def owner(path):
    """The component that owns a repository path (longest match), or None."""
    best = None
    for name, c in COMPONENTS.items():
        for o in c["owns"]:
            if (path == o or (o.endswith("/") and path.startswith(o))) and (best is None or len(o) > best[1]):
                best = (name, len(o))
    return best[0] if best else None


def gap_report():
    rows, levels = [], {"host": 0, "sdk": 0, "holo": 0, "cargo": 0, None: 0}
    for name, c in sorted(COMPONENTS.items()):
        levels[c["build"]] += 1
        rows.append((name, c["build"] or "-", len(c["tests"]), c.get("headset") or ""))
    w = max(len(r[0]) for r in rows)
    out = ["%-*s  build  tests  headset only" % (w, "component")]
    out += ["%-*s  %-5s  %5d  %s" % (w, *r) for r in rows]
    tested = sum(1 for c in COMPONENTS.values() if c["tests"])
    out.append("")
    out.append("%d components: %d with a unit test, %d without" % (len(COMPONENTS), tested, len(COMPONENTS) - tested))
    out.append("compile check on a PC: %d host, %d with the public SDKs, %d Go; %d only in prebuilt.yml (Holo root);"
               " %d nothing to build" % (levels["host"], levels["sdk"], levels["cargo"], levels["holo"], levels[None]))
    return "\n".join(out)


if __name__ == "__main__":
    print(gap_report())


def untested_changes(paths):
    """The components a change touches without touching any test (one of theirs, or any file in tests/): what
    tools/ci/pr_checks.py warns about. A warning, not an error: much of this project can only be checked on the
    headset, and the pull request says so."""
    if any(p.startswith("tests/") for p in paths):
        return []
    touched = {}
    for p in paths:
        n = owner(p)
        if n:
            touched.setdefault(n, set()).add(p)
    changed = set(paths)

    def tested(name, ps):
        # one of its listed tests changed, or the change adds a test_* file in the component itself
        return changed & set(COMPONENTS[name]["tests"]) or any(os.path.basename(p).startswith("test_") for p in ps)

    return sorted(n for n, ps in touched.items() if not tested(n, ps))
