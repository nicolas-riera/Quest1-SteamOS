// test_late_frame.c: the decoder's late frames and Steam's stream client (quest1_late_frame.h). Exits non-zero on a failure.
#include "quest1_late_frame.h"

#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); \
			fails++; \
		} \
	} while (0)
#define MS 1000000ull

int main(void)
{
	// a stream's first frame: a second from its first packet, for every client that polls
	struct q1_late_frame w = {.first_packet_ns = 1000 * MS, .poll_ns = 1000 * MS};
	CHECK(q1_late_frame_wait(&w, 1030 * MS));
	CHECK(q1_late_frame_wait(&w, 1999 * MS));
	CHECK(!q1_late_frame_wait(&w, 2000 * MS));
	w.first_packet_ns = 0;
	CHECK(!q1_late_frame_wait(&w, 1030 * MS));

	// later ones: the stream client's only, while the decoder holds its packet
	w = (struct q1_late_frame){.stream_client = true, .frames = 6422, .first_packet_ns = 1000 * MS, .packet = true, .poll_ns = 90000 * MS};
	CHECK(q1_late_frame_wait(&w, 90030 * MS));
	CHECK(q1_late_frame_wait(&w, 90119 * MS));
	CHECK(!q1_late_frame_wait(&w, 90120 * MS)); // a decoder that is stuck is still started again
	w.packet = false;
	CHECK(!q1_late_frame_wait(&w, 90030 * MS));
	w.packet = true;
	w.stream_client = false;
	CHECK(!q1_late_frame_wait(&w, 90030 * MS));

	if (!fails)
		printf("ok\n");
	return fails != 0;
}
