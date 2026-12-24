// A pipeline layout's bindings are known for as long as it lives (quest1_layoutbind.h).
#include "quest1_layoutbind.h"
#include <assert.h>

static struct qlb_table sets, pipes;

static void set_layout(uint64_t h, uint32_t binding, uint32_t stages)
{
	struct qlb_entry *e = qlb_put(&sets, h);
	e->s[0] = qlb_set_new(1);
	e->s[0]->b[0].binding = binding;
	e->s[0]->b[0].stages = stages;
}

int main(void)
{
	// one, then as many as dozens of streams make, all alive
	for (uint64_t i = 0; i < 5000; i++) {
		const uint64_t s = 0x1000 + i * 16, two[2] = {s, s};
		set_layout(s, (uint32_t)i, 16);
		qlb_pipe(&pipes, &sets, 0x900000 + i * 16, 2, two);
	}
	for (uint64_t i = 0; i < 5000; i++) {
		const uint64_t p = 0x900000 + i * 16;
		assert(qlb_has(&pipes, p, 0, (uint32_t)i, 16) && qlb_has(&pipes, p, 1, (uint32_t)i, 16));
		assert(!qlb_has(&pipes, p, 0, (uint32_t)i, 1) && !qlb_has(&pipes, p, 0, (uint32_t)i + 1, 16) && !qlb_has(&pipes, p, 2, (uint32_t)i, 16));
	}
	// its set layout is destroyed, and the handle is another one's: the pipeline layout is what it was
	qlb_del(&sets, 0x1000);
	set_layout(0x1000, 77, 1);
	assert(qlb_has(&pipes, 0x900000, 0, 0, 16) && !qlb_has(&pipes, 0x900000, 0, 77, 1));
	// the handle of a pipeline layout used again without a word: the new one counts
	const uint64_t s = 0x1000;
	qlb_pipe(&pipes, &sets, 0x900000, 1, &s);
	assert(!qlb_has(&pipes, 0x900000, 0, 0, 16) && qlb_has(&pipes, 0x900000, 0, 77, 1));
	// not known: everything
	const uint64_t no = 0x50;
	qlb_pipe(&pipes, &sets, 0x60, 1, &no);
	assert(qlb_has(&pipes, 0x60, 0, 3, 1) && qlb_has(&pipes, 0x70, 0, 3, 1) && qlb_has(&pipes, 0, 0, 3, 1));
	// all gone: nothing stays (the sanitizer looks for the rest)
	qlb_del(&pipes, 0x60);
	for (uint64_t i = 0; i < 5000; i++) {
		qlb_del(&sets, 0x1000 + i * 16);
		qlb_del(&pipes, 0x900000 + i * 16);
	}
	assert(!sets.count && !pipes.count);
	return 0;
}
