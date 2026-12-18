"""Boot performance investigations (PR #130 checklist, 2026-12-18).

Host-side parsers and headset samplers for the six open investigations:
  1. initramfs and filesystem mounts    analysis.parse_initramfs
  2. Steam and SteamVR disk I/O         samplers + analysis.analyze_io
  3. inherited SteamOS services         capture + analysis.analyze_services
  4. GPU initialization and shader cache analysis.parse_gpu_log / compare_gpu
  5. memory pressure and swap           samplers + analysis.analyze_memory
  6. earlier visual feedback            analysis.parse_visual

The headset scripts live in tools/headset-dev (boot-capture.py, boot-io.py, boot-mem.py); the
command-line front end is tools/boot-investigate.py. Nothing here imports anything outside the
standard library: python3 on the headset runs the samplers directly.
"""
