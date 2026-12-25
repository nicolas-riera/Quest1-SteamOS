// test_screen_light.c: how often the light of a 2D stream's screen is made (quest1_screen_light.h). On the PC: tests/test_native.py
#include <stdio.h>

#include "quest1_screen_light.h"

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void)
{
	// what vrcompositor draws, as traced
	CHECK(q1_light_part_of("distort_geom_simplified_ps.spv", false, true, 6) == Q1_LIGHT_SOURCE);
	CHECK(q1_light_part_of(NULL, true, false, 4) == Q1_LIGHT_SOURCE);
	CHECK(q1_light_part_of(NULL, false, false, 4) == Q1_LIGHT_NONE); // (the levels of an overlay's picture)
	CHECK(q1_light_part_of("distort_geom_ltc_diff_ps.spv", true, true, 6) == Q1_LIGHT_DIFFUSE);
	CHECK(q1_light_part_of("distort_geom_ltc_spec_ps.spv", false, true, 6) == Q1_LIGHT_SPECULAR);
	CHECK(q1_light_part_of("distort_geom_ps.spv", true, true, 144) == Q1_LIGHT_NONE);
	CHECK(q1_light_part_of("distort_geom_simplified_ps.spv", false, true, 144) == Q1_LIGHT_NONE);
	CHECK(q1_light_part_of(NULL, true, true, 6) == Q1_LIGHT_NONE);

	const uint64_t frame = 11111111;
	uint64_t t = 1000000000;
	struct q1_light l = {0};
	CHECK(q1_light_frame(&l, t) == Q1_LIGHT_ALL); // a new screen: all of it at once
	// then one part a frame at most, in their order, each as often as the others
	unsigned n[8] = {0}, order = 0;
	for (int i = 0; i < 10 * Q1_LIGHT_CYCLE; i++) {
		l.back_ns = t;
		const unsigned p = q1_light_frame(&l, t += frame);
		CHECK(p == 0 || p == Q1_LIGHT_SOURCE || p == Q1_LIGHT_DIFFUSE || p == Q1_LIGHT_SPECULAR);
		n[p]++;
		if (p && i < Q1_LIGHT_CYCLE)
			order = order * 10 + p;
	}
	CHECK(n[1] == 10 && n[2] == 10 && n[4] == 10 && order == 124);

	// the room view comes: none, once the surroundings are gone; they come back: all of it at once
	for (int i = 0; i < 20; i++) {
		l.room_ns = t;
		const unsigned p = q1_light_frame(&l, t += frame);
		CHECK(i < 9 || p == 0);
	}
	l.back_ns = t;
	CHECK(q1_light_frame(&l, t += frame) == Q1_LIGHT_ALL);
	// both on show: the light is seen
	l.back_ns = l.room_ns = t;
	unsigned any = 0;
	for (int i = 0; i < Q1_LIGHT_CYCLE; i++, l.back_ns = l.room_ns = t)
		any |= q1_light_frame(&l, t += frame);
	CHECK(any == Q1_LIGHT_ALL);
	// the screen went and another came
	CHECK(q1_light_frame(&l, t += 600000000) == Q1_LIGHT_ALL);
	printf("ok\n");
	return 0;
}
