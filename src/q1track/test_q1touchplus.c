// q1touchplus.h: the Touch Plus entry and table over a fake LCON entry, its radio type for both hands, its touches.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "q1touchplus.h"

static uint8_t lcon[Q1JEDI_ENTRY_SIZE];

int main(void)
{
	// LCON's entry as the library has it where q1jedi.h reads it (q1jedi_check), other bytes a pattern
	const uint32_t two = 2, four = 4;
	for (int i = 0; i < Q1JEDI_ENTRY_SIZE; i++)
		lcon[i] = (uint8_t)(i * 7 + 3);
	lcon[0] = 1, lcon[1] = Q1JEDI_HW_LCON;
	memcpy(lcon + 4, &two, 4);
	memcpy(lcon + 8, &four, 4);
	uint8_t pristine[Q1JEDI_ENTRY_SIZE];
	memcpy(pristine, lcon, sizeof(lcon));

	static const char none[] = "q1-no-firmware.bin";
	static uint8_t jedi[Q1JEDI_ENTRY_SIZE], tp[Q1JEDI_ENTRY_SIZE];
	q1jedi_entry(jedi, lcon, none, 0x1111222233334444ull);
	q1tp_entry(tp, lcon, none, 0x1111222233334444ull);
	assert(!memcmp(lcon, pristine, sizeof(lcon))); // LCON's own entry untouched
	// the Touch Plus entry: the Jedi's but for the hardware byte; the device type the HAL knows; no firmware file
	assert(tp[0] == 1 && tp[1] == Q1TP_HW && tp[1] == 0x17 && tp[4] == Q1TP_TYPE_AS && tp[4] == 4);
	for (int off = 0; off < Q1JEDI_ENTRY_SIZE; off++)
		if (off != 1)
			assert(tp[off] == jedi[off]);
	for (int off = 0x50; off <= 0x68; off += 8)
		assert(q1jedi_u64(tp + off) == (uint64_t)(uintptr_t)none);
	assert(q1jedi_u64(tp + 0x88) == 0x1111222233334444ull);
	assert(tp[0x98] == lcon[0x98]); // the pairing mode: the one the Quest 1's MCU does (docs, section 10)

	// the table: LCON first and untouched, then the Jedi, the Touch Plus, the end
	uint64_t table[4] = {1, 2, 3, 4};
	q1tp_table(table, lcon, jedi, tp);
	assert(table[0] == (uint64_t)(uintptr_t)lcon && table[1] == (uint64_t)(uintptr_t)jedi);
	assert(table[2] == (uint64_t)(uintptr_t)tp && table[3] == 0);

	// radio types, left (side 0) and right (side 1): only 0x17 controllers are Touch Plus
	for (uint32_t side = 0; side < 2; side++) {
		const uint32_t t = 0x1701 | side << 16, j = 0x1401 | side << 16, l = 0x1101 | side << 16;
		assert(q1tp_is_touchplus(t) && !q1tp_is_touchplus(j) && !q1tp_is_touchplus(l));
		assert(!q1tp_is_touchplus(0x1702 | side << 16) && !q1tp_is_touchplus(0x1601 | side << 16));
		// the version check is skipped for the two whose firmware is not known here, never for LCON
		assert(q1tp_skip_version_check(t) && q1tp_skip_version_check(j) && !q1tp_skip_version_check(l));
	}

	// the touches: +20 A/X, +21 B/Y, +22 trigger, +23 stick, +24 thumb rest, their proximity +25-29
	uint8_t rec[64];
	const struct { uint32_t bit; int field; } one[] = {
	    {0, 20}, {1, 21}, {2, 23}, {3, 24}, {4, 22}, // touches: A/X, B/Y, stick, thumb rest, trigger
	    {5, 25}, {6, 26}, {7, 28}, {8, 27}, {9, 29}, // proximity: A/X, B/Y, stick, trigger, thumb rest
	};
	for (unsigned i = 0; i < sizeof(one) / sizeof(one[0]); i++) {
		memset(rec, 0xee, sizeof(rec));
		q1tp_touches(rec, 1u << one[i].bit);
		for (int f = 20; f < 30; f++)
			assert(rec[f] == (f == one[i].field));
		assert(rec[19] == 0xee && rec[30] == 0xee); // nothing else is written
	}
	// the sixth touch and proximity (bits 10, 11) and the analog bytes have no field: nothing set
	memset(rec, 0xee, sizeof(rec));
	q1tp_touches(rec, 0xffff0c00u);
	for (int f = 20; f < 30; f++)
		assert(rec[f] == 0);
	// a thumb on the thumb rest, near it: the Jedi's bits differ there (its bit 3 is the trigger)
	q1tp_touches(rec, 1u << 3 | 1u << 9);
	assert(rec[24] == 1 && rec[29] == 1 && !rec[22] && !rec[27]);

	// by radio type, both hands: Touch Plus and Jedi decoded each their way, LCON and a short chunk left to LCON's decoder
	for (uint32_t side = 0; side < 2; side++) {
		memset(rec, 0xee, sizeof(rec));
		assert(q1tp_decode_touches(rec, 0x1701 | side << 16, 1u << 4, 1) && rec[22] == 1 && !rec[24]);
		assert(q1tp_decode_touches(rec, 0x1401 | side << 16, 1u << 4, 1) && rec[24] == 1 && !rec[22]);
		memset(rec, 0xee, sizeof(rec));
		assert(!q1tp_decode_touches(rec, 0x1101 | side << 16, 0x3ff, 1));
		assert(!q1tp_decode_touches(rec, 0x1701 | side << 16, 0x3ff, 0));
		for (int f = 20; f < 30; f++)
			assert(rec[f] == 0xee);
	}
	// trackingservice's LED model: 8000 for a Touch Plus told "Jedi", nothing of ours for anything else
	assert(q1tp_controller_model(Q1JEDI_CONTROLLER_TYPE, 1) == 8000);
	assert(!q1tp_controller_model(Q1JEDI_CONTROLLER_TYPE, 0) && !q1tp_controller_model(0, 1));
	assert(!q1tp_controller_model(Q1TP_CONTROLLER_TYPE_RUBY, 1)); // a real RUBY type gets Meta's own answer
	puts("q1touchplus: ok");
	return 0;
}
