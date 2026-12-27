// roomview_show.h: a pause of the cameras must not make vrcompositor import its pictures again, which leaves the room view black. vrcompositor's part is
// played as its disassembly has it (2.19.3, 2026-12-27: 0x175718, 0x174d68).
#include "roomview_show.h"

#include <cstdio>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

struct Compositor
{
	const uint8_t *state;
	const uint32_t &generation; // the provider's: a new one for each provider
	bool kind = false, imported = false;
	uint32_t of = 0;
	int imports = 0;
	//! A frame with the room view on. picture: a record is ready
	void Frame(bool picture)
	{
		if ((state[4] != 0) != kind)
			kind = state[4] != 0, imported = false;
		if (generation != of)
			of = generation, imported = false;
		if (picture && !imported)
			imported = true, imports++;
	}
};

int main()
{
	uint8_t state[8] = {};
	uint32_t generation = 1;
	Compositor c{state, generation};

	roomview::Show(state);
	CHECK("shown: all three set", state[2] && state[3] && state[4]);
	for (int i = 0; i < 100; i++)
		c.Frame(i % 3 == 0);
	CHECK("the pictures are imported once", c.imports == 1);

	for (int sleep = 0; sleep < 3; sleep++) {
		roomview::Pause(state);
		CHECK("paused: not to be shown", !state[2]);
		for (int i = 0; i < 100; i++) // vrcompositor draws on for a while before it is frozen
			c.Frame(false);
		roomview::Show(state);
		CHECK("back: shown", state[2]);
		for (int i = 0; i < 100; i++)
			c.Frame(i % 3 == 0);
	}
	CHECK("not again after a pause", c.imports == 1);

	roomview::Hide(state);
	CHECK("the provider ends: nothing left set", !state[2] && !state[3] && !state[4]);
	generation++;
	roomview::Show(state);
	c.Frame(true);
	CHECK("another provider's pictures are imported", c.imports == 2);

	printf("%d failed\n", failed);
	return failed != 0;
}
