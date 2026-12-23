// q1jedi.h on a fake libsyncboss image: all or nothing, the Jedi entry, the two patched functions.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "q1jedi.h"

static uint8_t image[Q1JEDI_IMAGE_END], pristine[Q1JEDI_IMAGE_END];

static void put64(uint32_t off, uint64_t v) { memcpy(image + off, &v, 8); }

// what the real library holds where q1jedi.h looks, as loaded (pointers relocated)
static void build(void)
{
	const uint64_t b = (uint64_t)(uintptr_t)image;
	const uint32_t two = 2, four = 4;
	uint8_t *lcon = image + Q1JEDI_LCON;
	memset(image, 0, sizeof(image));
	put64(Q1JEDI_TABLE_SLOT, b + Q1JEDI_TABLE);
	put64(Q1JEDI_TABLE, b + Q1JEDI_LCON);
	lcon[0] = 1, lcon[1] = Q1JEDI_HW_LCON;
	memcpy(lcon + 4, &two, 4);
	memcpy(lcon + 8, &four, 4);
	put64(Q1JEDI_LCON + 0x50, b + Q1JEDI_LCON_FWNAME);
	put64(Q1JEDI_LCON + 0x88, b + Q1JEDI_LCON_NOTIFY);
	lcon[0x98] = 1;
	memcpy(image + Q1JEDI_LCON_FWNAME, "lcon.bin", 9);
	memcpy(image + Q1JEDI_UP_TO_DATE, q1jedi_up_code, sizeof(q1jedi_up_code));
	memcpy(image + Q1JEDI_UPDATE, q1jedi_update_code, sizeof(q1jedi_update_code));
}

int main(void)
{
	const char *why;
	build();
	assert(q1jedi_check(image, &why) && !why);

	// one byte off anywhere it looks: refused
	const uint32_t at[] = {Q1JEDI_TABLE_SLOT, Q1JEDI_TABLE, Q1JEDI_TABLE + 8, Q1JEDI_LCON + 1, Q1JEDI_LCON + 4,
			       Q1JEDI_LCON + 0x88, Q1JEDI_LCON + 0x50, Q1JEDI_LCON_FWNAME, Q1JEDI_UP_TO_DATE + 12,
			       Q1JEDI_UPDATE + 4};
	for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
		build();
		image[at[i]] ^= 1;
		assert(!q1jedi_check(image, &why) && why);
	}

	build();
	memcpy(pristine, image, sizeof(image));
	static uint32_t tramp[8];
	static uint64_t table[3];
	static uint8_t entry[Q1JEDI_ENTRY_SIZE];
	static const char none[] = "q1-no-firmware.bin";
	q1jedi_patch(image, tramp, 0x1122334455667788ull, table, entry, none);

	// the table: LCON's own entry untouched and first, the Jedi one, the end
	uint64_t slot;
	memcpy(&slot, image + Q1JEDI_TABLE_SLOT, 8);
	assert(slot == (uint64_t)(uintptr_t)table);
	assert(table[0] == (uint64_t)(uintptr_t)image + Q1JEDI_LCON && table[1] == (uint64_t)(uintptr_t)entry && !table[2]);
	assert(!memcmp(image + Q1JEDI_LCON, pristine + Q1JEDI_LCON, Q1JEDI_ENTRY_SIZE));
	// the Jedi entry: LCON's but for the hardware byte, the device type and the firmware files
	assert(entry[0] == 1 && entry[1] == Q1JEDI_HW_JEDI && entry[4] == Q1JEDI_TYPE_JEDI);
	for (int off = 0; off < Q1JEDI_ENTRY_SIZE; off++)
		if (off != 1 && off != 4 && !(off >= 0x50 && off < 0x70))
			assert(entry[off] == pristine[Q1JEDI_LCON + off]);
	for (int off = 0x50; off <= 0x68; off += 8)
		assert(q1jedi_u64(entry + off) == (uint64_t)(uintptr_t)none);
	// firmware update: mov w0, #-1; ret
	uint32_t code[4];
	memcpy(code, image + Q1JEDI_UPDATE, 8);
	assert(code[0] == 0x12800000 && code[1] == 0xd65f03c0);
	// version check: jumps to the hook; the trampoline runs the four instructions and jumps behind them
	memcpy(code, image + Q1JEDI_UP_TO_DATE, 16);
	assert(code[0] == 0x58000051 && code[1] == 0xd61f0220);
	assert(q1jedi_u64((uint8_t *)(code + 2)) == 0x1122334455667788ull);
	assert(!memcmp(tramp, q1jedi_up_code, 16) && tramp[4] == 0x58000051 && tramp[5] == 0xd61f0220);
	assert(q1jedi_u64((uint8_t *)(tramp + 6)) == (uint64_t)(uintptr_t)image + Q1JEDI_UP_TO_DATE + 16);
	// patched once, not twice
	assert(!q1jedi_check(image, &why));

	// left (side 0) and right (side 1) Jedi controllers, not LCON
	assert(q1jedi_is_jedi(0x00001401) && q1jedi_is_jedi(0x00011401));
	assert(!q1jedi_is_jedi(0x00001101) && !q1jedi_is_jedi(0x00011101) && !q1jedi_is_jedi(0x00001402));
	puts("q1jedi: ok");
	return 0;
}
