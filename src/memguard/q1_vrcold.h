// SPDX-License-Identifier: MIT
// q1_vrcold.h: what SteamVR holds and does not touch is packed beside a PC game.
//
// vrcompositor has 167 MB of its own and touched 6 of them in 90 s beside a game, vrserver 3 of 28 (clear_refs, 2026-12-27). The rest is
// what was left over from its start, the most of it empty: 146 MB took 11 MB in zram. The kernel never packed it, since the unit is
// protected (MemoryLow=700M, for the pages it does work with). So q1-memguard asks for it, once a game has loaded: it brings the unit
// down to VRCOLD_KEEP_MB, which the kernel does from the pages that were left alone the longest. The limit goes right after.
#ifndef Q1_VRCOLD_H
#define Q1_VRCOLD_H

#define VRCOLD_UNIT "quest1-steamvr.service" //!< vrserver and vrcompositor (its web UI has moved to the dashboard's unit: q1_webtrim.h)
#define VRCOLD_KEEP_MB 48  //!< at 28 everything worked, with a few hundred pages read back; at 14 it read back what it had just lost
#define VRCOLD_WORTH_MB 40 //!< less than this above it is left alone
#define VRCOLD_AFTER_S 20  //!< a game's start, when SteamVR loads its controllers' models
#define VRCOLD_AGAIN_S 120 //!< and again when it has grown (SteamVR started anew beside the game)

//! What to bring SteamVR's unit down to now, in bytes; -1: nothing to do. game_s: for how long the game has run, 0: none does.
//! last_s: how long ago this was done, below 0: never beside this game. used: the unit's memory.current.
static inline long long vrcold_high(double game_s, double last_s, long long used)
{
	const long long keep = (long long)VRCOLD_KEEP_MB << 20;
	if (game_s < VRCOLD_AFTER_S || (last_s >= 0 && last_s < VRCOLD_AGAIN_S) || used < keep + ((long long)VRCOLD_WORTH_MB << 20))
		return -1;
	return keep;
}

#endif
