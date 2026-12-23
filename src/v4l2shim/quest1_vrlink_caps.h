// What this headset's SteamVR says it can do, as Steam Link VR sends it to the PC (issue #86, docs/streaming.md
// "2026-12-23: the PC's keyboard closes at once while a game runs").
//
// The two SteamVRs of a stream exchange a 64-bit list of capabilities, and each keeps what both have. The PC's
// vrcompositor (2.19.7) looks at number 36 in the Frame's joined dashboard: without it, while a game runs, it takes the
// input focus from every overlay at every frame, and SteamVR closes a keyboard whose overlay loses the focus. The
// PC's SteamVR has 36, the headset's 2.19.3 does not know it yet (the Frame's next systems do, with 2.19.7).
// It is the only thing the PC's 36 is asked for (one place in vrcompositor, none in vrserver, vrclient's callers and
// driver_vrlink), so the headset has nothing to do for it but say so.
#ifndef QUEST1_VRLINK_CAPS_H
#define QUEST1_VRLINK_CAPS_H

#include <stdint.h>

#define Q1_CAP(n) (1ull << (n))
#define Q1_CAPS_OWN 0                  //!< the list asked for: this SteamVR's own (1: this Steam's, 2 and 3: the PC's)
#define Q1_CAP_OVERLAY_FOCUS Q1_CAP(36)
// The numbers vrlink itself asks for (the joined dashboard 25 and 27, 45 and 47): a list without them is not one, or not
// that of a SteamVR this was read in, and is left as it is.
#define Q1_CAPS_KNOWN (Q1_CAP(25) | Q1_CAP(27) | Q1_CAP(45) | Q1_CAP(47))

static inline uint64_t q1_caps_told(int list, uint64_t caps)
{
	if (list != Q1_CAPS_OWN || (caps & Q1_CAPS_KNOWN) != Q1_CAPS_KNOWN)
		return caps;
	return caps | Q1_CAP_OVERLAY_FOCUS;
}

#endif
