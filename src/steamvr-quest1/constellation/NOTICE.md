# The constellation tracker, vendored from thaytan's Monado branch

The files in this folder that carry a copyright line come from Jan Schmidt's (thaytan's) Monado branch
`dev-constellation-controller-tracking` (https://gitlab.freedesktop.org/thaytan/monado), commit
`b1c850a015d2d3776414b31168e8f135990c0d8f` (2026-07-06). They are the constellation tracker Monado uses for the Rift
CV1/S and the WMR controllers: blob tracking that keeps LED labels from frame to frame, pose scoring, the
correspondence search, and Lambda Twist P3P.

## Licences

Each file keeps its licence header. Every one of them is available under the Boost Software License 1.0
([LICENSE-BSL-1.0.txt](LICENSE-BSL-1.0.txt)), which is the licence used here. Some files are also offered under the
LGPL-2.0+ or GPL-2.0+, as their headers say. `t_led_models.c` has no header in the branch; it is under Monado's
licence, BSL-1.0.

| File here | Path in the branch | Licence (header) |
| --- | --- | --- |
| `blobwatch.c`, `blobwatch.h`, `camera_model.h` | `src/xrt/tracking/constellation/internal/` | LGPL-2.0+ or BSL-1.0 (Philipp Zabel) |
| `correspondence_search.c/.h`, `pose_metrics.c/.h` | same | BSL-1.0 (Jan Schmidt) |
| `ransac_pnp.h` | same | BSL-1.0 (Philipp Zabel) |
| `lambdatwist/*.h` | `src/xrt/tracking/constellation/internal/lambdatwist/` | GPL-2.0+ or BSL-1.0 (Philipp Zabel, Jan Schmidt) |
| `t_led_models.c` | `src/xrt/tracking/constellation/` | none (Monado: BSL-1.0) |
| `tracking/t_led_models.h` | `src/xrt/include/tracking/` | LGPL-2.0+ or BSL-1.0 (Philipp Zabel) |

## Written for Quest1-SteamOS (MIT, like the rest of the repository)

- `constellation_all.h`: builds the vendored C files as one C++ translation unit inside the driver, with the few
  adaptations C++ needs (`void *` conversions, enum operators, `qsort_r`).
- `ransac_pnp_q1.h`: `ransac_pnp_pose` without OpenCV (the branch calls OpenCV's `solvePnPRansac`): Lambda Twist P3P
  hypotheses on the labelled blobs, the one with most LEDs within 3 px kept, then refined by Gauss-Newton.
- Stand-ins for the Monado headers the vendored files include, with Monado's layouts and conventions:
  `xrt/xrt_defines.h`, `xrt/xrt_config_have.h`, `xrt/xrt_device.h`, `util/u_time.h`, `util/u_frame.h`,
  `util/u_logging.h`, `os/os_time.h`, `math/m_api.h`, `math/m_vec3.h`, `tracking/t_camera_models.h`.

## Changes to the vendored files

Each change is marked `Quest1-SteamOS` in the code.

- `blobwatch.c/.h`: `blobwatch_process_blobs`, which tracks blobs the caller found (the driver's own detector, or a
  recording) instead of finding them in a frame. `blobwatch_process` is split in two for that; its tracking half is
  unchanged.
- `pose_metrics.c/.h`: `likely_leds`, the LEDs a pose should show, each weighted by how likely it shows at its angle
  to the camera (`visibility_weight` in the LED model). The "two thirds of the visible LEDs matched" rules use it. The
  Quest 1's cameras see an LED as less than a pixel at arm's length, so the match radius has a floor
  (`min_match_radius_px`). The fields of one designated initializer are put in declaration order, and enum casts are
  added, as C++ needs.
- `correspondence_search.c`: the casts C++ needs.
- `tracking/t_led_models.h`: relative includes; the two optional fields above (0 or NULL: thaytan's behaviour).
