# The engine of Encore: whose code this is

This folder makes two programs, `encore-engine` and `encore-cli`. They are a **derivative of Venture** and are under its licence,
the **GNU General Public License, version 3 or later** ([LICENSE](LICENSE)). The rest of this repository is under the MIT licence
and has no code of this folder's in it; the two speak to each other as separate programs (a command line, lines of JSON).

- **Source**: [Venture](https://github.com/Villagers654/Venture), "the Meta Quest emulator", by Villagers654 and its contributors.
  Version 0.3.3, commit `c5432a1fc509b2a7de7116a0cfd1b19a0159bf00` (2026-12-25), archive SHA-256 in [upstream](upstream).
- **It is not copied here.** `build.sh` downloads that commit and makes our version of it, so its files keep their copyright
  lines as their authors wrote them. Venture's own list of the work it is built on (`LICENSES/THIRD_PARTY_NOTICES.md` there:
  musl, the Android Open Source Project, Dynarmic and others) stays true for what is kept.
- **What we changed**, 2026-12-24:
  - `cut.txt`: what is deleted (the ARM translator but for 32-bit games on arm64, the launcher, Steam's API, Windows, Android hosts, the mirror window...);
  - `patches/`: changes to its files, each with its reason;
  - `files/`: files of ours, added or put in the place of Venture's, under the same licence;
  - `files/src/runtime/hle/vulkan/bound_sets.cpp`: Venture's file of this name, changed (2026-12-30: what is bound where a game bound nothing; the reasons are at its top);
  - `files/src/runtime/hle/libc/guest_a64_math.c`: three functions of Arm's [optimized-routines](https://github.com/ARM-software/optimized-routines) v23.01, by Arm Limited
    (MIT OR Apache-2.0 WITH LLVM-exception; its changes are at the top of the file);
  - `files/src/encore/pc_games.h`, `pc_rules.h`: the PC games of Meta's store. Ours; the names of Meta's documents, and how a build's list and pieces are asked for, were
    learnt from Venture's sister project [RiftLift](https://github.com/Villagers654/RiftLift) (GPL-3.0), whose code is not in it;
  - `files/CMakeLists.txt`: our build, for the headset's CPU alone; `files/cmake/mimalloc.patch`: a change to the malloc that it downloads (mimalloc, Microsoft, MIT licence).
- **Used unchanged, from Venture's own release of that version**, which the headset downloads from Venture's page: the Java half
  (`venture-java-bridge.jar`, dex2jar, ASM; `venture-framework.jar` gets the empty methods named in `src/encore/encore-setup.py`, on the headset), the Temurin JRE 21, ANGLE, FFmpeg (LGPL) and SQLite. Their licences are in
  that archive (`licenses/`) and are kept beside them.

Who gets our binaries gets their source here: this folder, and the commit above.

Not affiliated with Venture, Meta or Valve. What of Venture we chose not to take, and why, is in
[docs/quest-games.md](../../docs/quest-games.md).
