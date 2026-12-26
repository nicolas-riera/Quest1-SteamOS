// test_pad_rumble.c: a gamepad's two motors on two controllers (quest1_pad_rumble.h). Exits non-zero on a failure.
#include "quest1_pad_rumble.h"

#include <math.h>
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

static struct q1_rumble ask(float amplitude, float frequency)
{
	return (struct q1_rumble){.duration_s = 0.1f, .frequency = frequency, .amplitude = amplitude};
}

int main(void)
{
	struct q1_rumble m[2] = {{0}};
	// the strong motor alone, as the client says it: left, then right with nothing. Both hands feel it, the second call does not stop it
	struct q1_rumble r = q1_rumble_both(m, 0, ask(0.8f, 80), 1000 * MS);
	CHECK(r.amplitude == 0.8f && r.frequency == 80);
	r = q1_rumble_both(m, 1, ask(0, 200), 1000 * MS);
	CHECK(r.amplitude == 0.8f && r.frequency == 80 && fabsf(r.duration_s - 0.1f) < 1e-4f);
	// the weak one alone
	r = q1_rumble_both(m, 0, ask(0, 80), 1020 * MS);
	r = q1_rumble_both(m, 1, ask(0.3f, 200), 1020 * MS);
	CHECK(r.amplitude == 0.3f && r.frequency == 200);
	// both: the stronger
	r = q1_rumble_both(m, 0, ask(0.5f, 80), 1040 * MS);
	CHECK(r.amplitude == 0.5f);
	r = q1_rumble_both(m, 1, ask(0.9f, 200), 1040 * MS);
	CHECK(r.amplitude == 0.9f && r.frequency == 200);
	// the game stops: nothing is left of either
	q1_rumble_both(m, 0, ask(0, 80), 1060 * MS);
	r = q1_rumble_both(m, 1, ask(0, 200), 1060 * MS);
	CHECK(r.amplitude == 0);
	// a motor that was not told to stop does not come back once its time is over
	q1_rumble_both(m, 0, ask(0.8f, 80), 2000 * MS);
	r = q1_rumble_both(m, 1, ask(0, 200), 2060 * MS);
	CHECK(r.amplitude == 0.8f && fabsf(r.duration_s - 0.04f) < 1e-4f);
	r = q1_rumble_both(m, 1, ask(0, 200), 2200 * MS);
	CHECK(r.amplitude == 0);
	return fails != 0;
}
