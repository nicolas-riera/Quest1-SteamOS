// q1touchplus.h: what libq1jedi would add to Meta's Quest 1 libsyncboss for a Quest 3 "Touch Plus" controller (issue #78,
// docs/controllers-native.md section 10), on top of q1jedi.h's Quest 2 changes and their checks. Logic only: tested by
// test_q1touchplus.c; not used by q1jedi.c yet (the section says what the integration needs and why it waits for the
// first test of the pairing).
//
// Read on 2026-12-23 in Meta's libraries, nothing of them copied:
//  - the Quest 1's libsyncboss (built 2022-10-27, v2.28.0) knows one controller, LCON; its type names stop at Raven (8);
//  - the Quest 2's last one (v72 OTA, built 2025-01-16) has an entry for radio hardware byte 0x17, device type 11, files
//    ruby_prq_archive.bin and elk/deerfly firmware: "Ruby PRQ"; v72's tracking engine names it the final Ruby device type
//    (constellation.device_type.rubyprq_as_final_device_type). github.com/Noculus-VR/TouchPlus-on-Quest-1 saw a retail
//    Touch Plus advertise 23 (0x17) to a Quest 1. Every field of that entry the Quest 1's library reads is the Jedi's
//    (and so LCON's: side codes 0 left 1 right, pairing mode 1, IR LED flag 1), except the type, the files and the radio
//    decoder ("crystal" there, "rainier" for a Jedi);
//  - crystal's decoder caches the same chunks 0-4, 6, 8, 9, 11 as rainier's, at the same sizes; its touch chunk (5) is
//    four bytes, not two, and orders the bits otherwise (q1tp_touches); chunks 7 and 10 are unknown to it, 14, 15 and
//    17-21 are new. The Quest 1's own processor skips a chunk it does not know and goes on with the packet.
// The Touch Plus gets the Jedi's device type (4): the sensors HAL and trackingservice know that one, and Noculus' build
// does the same. What tells it apart is the hardware byte of its radio type (libsyncboss' cache entry, +16).
#ifndef Q1TOUCHPLUS_H
#define Q1TOUCHPLUS_H

#include "q1jedi.h"

#define Q1TP_HW 0x17                   // Ruby PRQ: the radio hardware byte of a retail Touch Plus
#define Q1TP_TYPE_AS Q1JEDI_TYPE_JEDI  // the device type the sensors HAL and trackingservice are told
#define Q1TP_LIST_TYPE 11              // what /run/q1track/controllers says: the Quest 2 v72 library's type for it (the Quest 3's
                                       // own library numbers it 10; the number is ours to choose, kept as the first one read)

// trackingservice's side, read in the Quest 3's last image (build 53145330037100520, 2026-12-23): OVR::Sensors::ControllerType
// 6 is RUBYPRQ there, and its getControllerModel table gives it LED model 8000, as it gives RUBY (type 4). The Quest 1's
// table stops at type 5 (it knows RUBY, 8000, not RUBYPRQ): told "Jedi" (type 1), a Touch Plus is to get 8000 by its
// address, as q1jedi.c gives a Jedi 7001. Whether the Quest 1's engine can use that model: docs, section 10.
#define Q1TP_CONTROLLER_TYPE_Q3 6
#define Q1TP_CONTROLLER_TYPE_RUBY 4
#define Q1TP_LED_MODEL 8000

// The LED model trackingservice is given for a controller told "Jedi" (type 1): 8000 when its address is a Touch Plus's,
// 0 for "not ours to answer" (q1jedi.c then answers as before).
static inline int q1tp_controller_model(int controller_type, int is_touchplus)
{
	return controller_type == Q1JEDI_CONTROLLER_TYPE && is_touchplus ? Q1TP_LED_MODEL : 0;
}

// a device's radio type: byte 0 is 1 (a controller), byte 1 its hardware, byte 2 its side
static inline int q1tp_is_touchplus(uint32_t pulsar_type)
{
	return (pulsar_type & 0xff) == 1 && ((pulsar_type >> 8) & 0xff) == Q1TP_HW;
}

// The Touch Plus entry, from LCON's, as q1jedi_entry makes the Jedi one: only the hardware byte differs from it. Its
// firmware files get a name that does not exist; its radio handler is `notify` (q1jedi.c's, which takes both).
static inline void q1tp_entry(uint8_t entry[Q1JEDI_ENTRY_SIZE], const uint8_t *lcon, const char *no_firmware, uint64_t notify)
{
	q1jedi_entry(entry, lcon, no_firmware, notify);
	entry[1] = Q1TP_HW;
}

// The library's type table with both added: {LCON, Jedi, Touch Plus, NULL}. To be written last, as q1jedi_patch does.
static inline void q1tp_table(uint64_t table[4], const uint8_t *lcon, const uint8_t *jedi, const uint8_t *touchplus)
{
	table[0] = (uint64_t)(uintptr_t)lcon;
	table[1] = (uint64_t)(uintptr_t)jedi;
	table[2] = (uint64_t)(uintptr_t)touchplus;
	table[3] = 0;
}

// The firmware version check answers "up to date" for both: no firmware of theirs is known here, and a mismatch makes the
// library drop all of the controller's data (docs/controllers-native.md section 3). Every other controller: Meta's check.
static inline int q1tp_skip_version_check(uint32_t pulsar_type)
{
	return q1jedi_is_jedi(pulsar_type) || q1tp_is_touchplus(pulsar_type);
}

// The touch sensors of the input record (record 8: +20 A/X, +21 B/Y, +22 trigger, +23 stick, +24 thumb rest, +25-29 their
// proximity in the same order) from a Touch Plus's chunk 5, its first two bytes. As crystal_send_input_data in the Quest 2's
// library reads them (2026-12-23): bits 0-4 the touches of A/X, B/Y, stick, thumb rest, trigger; bits 5-9 the proximity of
// A/X, B/Y, stick, trigger, thumb rest; bits 10 and 11 a sixth touch and proximity that the Quest 1's record has no field for
// (the Quest 2's library fills that field with the trigger's for a Jedi). Bytes 2 and 3 are two analog values (/255) that
// only a record of later builds carries. Not yet seen on the wire.
static inline void q1tp_touches(uint8_t *record, uint32_t raw)
{
	static const uint8_t touch[5] = {0, 1, 3, 4, 2}; // bit i -> field: A/X, B/Y, stick, thumb rest, trigger
	static const uint8_t prox[5] = {0, 1, 3, 2, 4};  // bit 5 + i -> field: A/X, B/Y, stick, trigger, thumb rest
	for (int i = 0; i < 5; i++) {
		record[20 + touch[i]] = raw >> i & 1;
		record[25 + prox[i]] = raw >> (5 + i) & 1;
	}
}

// The touches of a controller's input record, by its radio type: a Jedi's or a Touch Plus's decoding over LCON's, when its
// whole touch chunk came (`whole`); else what LCON's decoder wrote stays. 1 when it wrote.
static inline int q1tp_decode_touches(uint8_t *record, uint32_t pulsar_type, uint32_t raw, int whole)
{
	if (!whole)
		return 0;
	if (q1tp_is_touchplus(pulsar_type))
		q1tp_touches(record, raw);
	else if (q1jedi_is_jedi(pulsar_type))
		q1jedi_touches(record, raw);
	else
		return 0;
	return 1;
}

#endif
