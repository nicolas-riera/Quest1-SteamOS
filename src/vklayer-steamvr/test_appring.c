// test_appring.c: quest1_appring.h, which of vrcompositor's frames an app's next picture waits for. Exits 0 when every check passes.
// Built and run by tests/test_native.py.
#include <stdio.h>

#include "quest1_appring.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

int main(void)
{
	CHECK(q1_app_ring_wait(2304, true, true, true) == 2303);
	// the first pictures: nothing before them to wait for less
	CHECK(q1_app_ring_wait(0, true, true, true) == 0 && q1_app_ring_wait(1, true, true, true) == 1);
	// a submission with work or signals of its own, the process' own semaphore, a program that is not SteamVR's client
	CHECK(q1_app_ring_wait(2304, false, true, true) == 2304);
	CHECK(q1_app_ring_wait(2304, true, false, true) == 2304);
	CHECK(q1_app_ring_wait(2304, true, true, false) == 2304);

	// The ring itself: whatever the order of the two sides, the texture written is never one that a frame in flight may read.
	// Picture k is signalled (value k) by the end of the first frame that shows it; frames show the newest finished picture.
	for (unsigned seed = 1; seed < 2000; seed++) {
		unsigned r = seed, newest = 0, shown = 0, reading = 0, drawing = 1;
		uint64_t signalled = 0;
		for (int step = 0; step < 60; step++) {
			r = r * 1103515245u + 12345u;
			switch ((r >> 16) % 3) {
			case 0: // vrcompositor starts a frame with the newest picture, if none is running
				if (!reading)
					reading = shown = newest;
				break;
			case 1: // ... and ends it
				if (reading > signalled)
					signalled = reading;
				reading = 0;
				break;
			case 2: // the app draws picture `drawing` once its wait lets it, then it is the newest
				if (signalled < q1_app_ring_wait(drawing - 1, true, true, true))
					break;
				CHECK(!reading || reading % 3 != drawing % 3);
				newest = drawing++;
				break;
			}
		}
		(void)shown;
		if (failed)
			break;
	}
	return failed;
}
