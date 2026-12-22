// test_vp9: what the VA-API driver reads and writes of a VP9 frame (quest1_vp9.h), on headers written here bit by bit.
// Exits 0 when every check passes. Build anywhere: cc -std=gnu11 -O2 -o test_vp9 test_vp9.c
#include <stdio.h>
#include <string.h>

#include "quest1_vp9.h"

static int fails;

static void check(const char *what, bool ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

static uint8_t f[16];
static uint32_t at;

static void put(uint32_t v, int n)
{
	for (int i = n - 1; i >= 0; i--, at++)
		if (v >> i & 1)
			f[at / 8] |= (uint8_t)(0x80 >> at % 8);
}

// frame_marker, profile, show_existing_frame, frame_type (1: not a key frame), show_frame, error_resilient_mode
static void start(uint32_t profile_bits, bool existing, bool inter, bool shown, bool resilient)
{
	memset(f, 0, sizeof(f));
	at = 0;
	put(2, 2);
	put(profile_bits, 2);
	put(existing, 1);
	put(inter, 1);
	put(shown, 1);
	put(resilient, 1);
}

int main(void)
{
	bool shown = false;
	uint8_t refresh = 0, show = 0;

	start(0, false, false, true, false);
	put(0x498342, 24);
	check("a key frame is shown and fills every slot", q1vp9_header(f, sizeof(f), &shown, &refresh) && shown && refresh == 0xff);

	start(0, false, true, true, false);
	put(3, 2); // reset_frame_context
	put(0x05, 8);
	check("a shown frame has no intra_only bit", q1vp9_header(f, sizeof(f), &shown, &refresh) && shown && refresh == 0x05);

	start(0, false, true, true, true);
	put(0x81, 8);
	check("an error resilient frame has no reset_frame_context", q1vp9_header(f, sizeof(f), &shown, &refresh) && refresh == 0x81);

	start(0, false, true, false, false);
	put(0, 1);
	put(0, 2);
	put(0x10, 8);
	check("a hidden frame", q1vp9_header(f, sizeof(f), &shown, &refresh) && !shown && refresh == 0x10);
	// frame_marker 10, profile 00, show_existing_frame 1, slot 100
	check("it is shown from its slot", q1vp9_show_existing(refresh, &show) && show == 0x8c);

	start(0, false, true, false, false);
	put(1, 1);
	put(0, 2);
	put(0x498342, 24);
	put(0x40, 8);
	check("a hidden intra-only frame", q1vp9_header(f, sizeof(f), &shown, &refresh) && !shown && refresh == 0x40);

	start(0, false, true, false, false);
	put(1, 1);
	put(0, 2);
	put(0x123456, 24);
	check("an intra-only frame with a wrong sync code is refused", !q1vp9_header(f, sizeof(f), &shown, &refresh));

	check("no slot, nothing to show", !q1vp9_show_existing(0, &show));
	check("the lowest slot of several", q1vp9_show_existing(0xa8, &show) && show == 0x8b);

	start(0, true, false, false, false);
	check("a show_existing_frame is not a frame to decode", !q1vp9_header(f, sizeof(f), &shown, &refresh));
	start(2, false, false, true, false); // profile_low_bit 1
	check("profile 1 is refused", !q1vp9_header(f, sizeof(f), &shown, &refresh));
	start(0, false, false, true, false);
	check("a frame cut short is refused", !q1vp9_header(f, 2, &shown, &refresh));
	return fails != 0;
}
