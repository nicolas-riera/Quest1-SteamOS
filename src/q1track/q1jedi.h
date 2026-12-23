// q1jedi.h: what libq1jedi changes in Meta's Quest 1 libsyncboss so that a Quest 2 Touch controller ("Jedi") is
// taken, and the checks that come first (q1jedi.c applies it on the headset, test_q1jedi.c on a fake image).
//
// Read in Meta's library (Quest 1 build 49845030443200410, stock sha1 85a1788113f1faff2af91cd204f9d59a01e1040a;
// 2026-12-23), after the Magisk module github.com/Juspertinry/q2ctrl-module, which makes the same three changes to
// the file (nothing of it is copied):
//  - the library knows controllers by a table of type entries reached through one pointer (offset 0x45fe0); it has
//    one, LCON (the Quest 1's, radio hardware byte 0x11, device type 2). A second entry for 0x14 (device type 4,
//    Jedi), a copy of LCON's: same radio records, same side codes, same pairing;
//  - pulsar_mgr_input_fw_up_to_date_by_cache (0x1214c) compares the controller's versions with the entry's: a
//    Jedi's are never LCON's (all its data would be dropped), and for 0x14 the library also reads a third version
//    through entry+0x28, which the copy does not have (NULL). For a Jedi it answers yes;
//  - pulsar_mgr_input_update_firmware (0x11f9c) is made to fail for every controller: with the copied entry, an
//    update would write Quest 1 firmware into a Quest 2 controller. This project never updates controller firmware
//    anyway (docs/tracking-6dof.md), and the Quest 1's system has no jedi_archive.bin.
// And a fourth of ours: the Jedi entry's radio handler is LCON's with other callbacks, for the thumb rest, a sensor the Quest 1's
// controller does not have: its decoder leaves the field of the record empty (q1jedi_touches).
// All of it or nothing: any byte that differs from what was read leaves the library as it was, and a Quest 2
// controller is then refused as before.
#ifndef Q1JEDI_H
#define Q1JEDI_H

#include <stdint.h>
#include <string.h>

#define Q1JEDI_TABLE_SLOT 0x45fe0 // the pointer to the table (in the RELRO page: read-only once loaded)
#define Q1JEDI_TABLE 0x46008      // {entry LCON, NULL}
#define Q1JEDI_LCON 0x459d0       // the LCON entry
#define Q1JEDI_ENTRY_SIZE 0xa0
#define Q1JEDI_LCON_NOTIFY 0x1cb40 // LCON_process_notification, at entry+0x88
#define Q1JEDI_LCON_FWNAME 0x2d100 // "lcon.bin", at entry+0x50
#define Q1JEDI_UP_TO_DATE 0x1214c
#define Q1JEDI_UPDATE 0x11f9c
#define Q1JEDI_CALLBACKS 0x45a70   // LCON's: {unknown chunks: none, keep a chunk, ?, the touches of the input record}
#define Q1JEDI_KEEP 0x1da1c
#define Q1JEDI_TOUCHES 0x1dc64
#define Q1JEDI_PROCESS 0x1fa7c // what LCON_process_notification calls with those callbacks, for any controller
#define Q1JEDI_IMAGE_END 0x5f000 // past everything read here

#define Q1JEDI_HW_LCON 0x11
#define Q1JEDI_HW_JEDI 0x14
#define Q1JEDI_TYPE_JEDI 4 // syncboss device type

// the first instructions of the two functions; those of UP_TO_DATE move to the trampoline (none depends on where it is)
static const uint32_t q1jedi_up_code[4] = {0xd101c3ff, 0xf9001bf8, 0xa9045bf7, 0xa90553f5};
static const uint32_t q1jedi_process_code = 0xd10683ff;
static const uint32_t q1jedi_update_code[2] = {0xd10183ff, 0xa90263f9};

// ldr x17, #8 ; br x17 ; .quad to   (x17 is the linker's scratch register: free at a function's entry)
static inline void q1jedi_jump(uint32_t at[4], uint64_t to)
{
	at[0] = 0x58000051;
	at[1] = 0xd61f0220;
	memcpy(at + 2, &to, sizeof(to));
}

static inline uint64_t q1jedi_u64(const uint8_t *p)
{
	uint64_t v;
	memcpy(&v, p, sizeof(v));
	return v;
}

// 1 when the loaded library at `base` is the one all of this was read in; else what differs is in *why
static inline int q1jedi_check(const uint8_t *base, const char **why)
{
	static const uint8_t head[12] = {0x01, Q1JEDI_HW_LCON, 0, 0, 2, 0, 0, 0, 4, 0, 0, 0};
	const uint64_t b = (uint64_t)(uintptr_t)base;
	const uint8_t *lcon = base + Q1JEDI_LCON;
	*why = 0;
	if (q1jedi_u64(base + Q1JEDI_TABLE_SLOT) != b + Q1JEDI_TABLE || q1jedi_u64(base + Q1JEDI_TABLE) != b + Q1JEDI_LCON ||
	    q1jedi_u64(base + Q1JEDI_TABLE + 8) != 0)
		*why = "type table";
	else if (memcmp(lcon, head, sizeof(head)) || q1jedi_u64(lcon + 0x88) != b + Q1JEDI_LCON_NOTIFY ||
		 q1jedi_u64(lcon + 0x50) != b + Q1JEDI_LCON_FWNAME || memcmp(base + Q1JEDI_LCON_FWNAME, "lcon.bin", 9))
		*why = "LCON entry";
	else if (q1jedi_u64(base + Q1JEDI_CALLBACKS) || q1jedi_u64(base + Q1JEDI_CALLBACKS + 8) != b + Q1JEDI_KEEP ||
		 q1jedi_u64(base + Q1JEDI_CALLBACKS + 24) != b + Q1JEDI_TOUCHES ||
		 memcmp(base + Q1JEDI_PROCESS, &q1jedi_process_code, sizeof(q1jedi_process_code)))
		*why = "radio decoder";
	else if (memcmp(base + Q1JEDI_UP_TO_DATE, q1jedi_up_code, sizeof(q1jedi_up_code)))
		*why = "firmware version check";
	else if (memcmp(base + Q1JEDI_UPDATE, q1jedi_update_code, sizeof(q1jedi_update_code)))
		*why = "firmware update";
	return *why == 0;
}

// The Jedi entry, from the LCON one. Its firmware files get a name that does not exist, should an update ever be
// reached some other way.
static inline void q1jedi_entry(uint8_t entry[Q1JEDI_ENTRY_SIZE], const uint8_t *lcon, const char *no_firmware, uint64_t notify)
{
	const uint32_t type = Q1JEDI_TYPE_JEDI;
	const uint64_t name = (uint64_t)(uintptr_t)no_firmware;
	memcpy(entry, lcon, Q1JEDI_ENTRY_SIZE);
	entry[1] = Q1JEDI_HW_JEDI;
	memcpy(entry + 4, &type, sizeof(type));
	for (int off = 0x50; off <= 0x68; off += 8)
		memcpy(entry + off, &name, sizeof(name));
	memcpy(entry + 0x88, &notify, sizeof(notify));
}

// The changes, once q1jedi_check said yes and the pages are writable. `tramp` (8 words) becomes the original
// version check, to be called for every other controller; `hook` is what replaces it; `table` (3 pointers) and
// `entry` must live as long as the library.
static inline void q1jedi_patch(uint8_t *base, uint32_t tramp[8], uint64_t hook, uint64_t table[3],
				uint8_t entry[Q1JEDI_ENTRY_SIZE], const char *no_firmware, uint64_t notify)
{
	uint32_t code[4];
	memcpy(tramp, base + Q1JEDI_UP_TO_DATE, 16);
	q1jedi_jump(tramp + 4, (uint64_t)(uintptr_t)base + Q1JEDI_UP_TO_DATE + 16);
	q1jedi_jump(code, hook);
	memcpy(base + Q1JEDI_UP_TO_DATE, code, sizeof(code));
	code[0] = 0x12800000; // mov w0, #-1
	code[1] = 0xd65f03c0; // ret
	memcpy(base + Q1JEDI_UPDATE, code, 8);
	// the table last: no Jedi is known before the two functions above are changed
	q1jedi_entry(entry, base + Q1JEDI_LCON, no_firmware, notify);
	table[0] = (uint64_t)(uintptr_t)base + Q1JEDI_LCON;
	table[1] = (uint64_t)(uintptr_t)entry;
	table[2] = 0;
	const uint64_t t = (uint64_t)(uintptr_t)table;
	memcpy(base + Q1JEDI_TABLE_SLOT, &t, sizeof(t));
}

// A radio packet's decoding, as LCON_process_notification checks its length
static inline int q1jedi_whole(uint32_t len) { return (len & 0xff) > 0x12 && ((len - 0x13) & 0xff) < 0x35; }

// The touch sensors of the input record (docs/controllers-native.md, record 8) from a Jedi's own chunk 5. LCON's is one byte: A/X, B/Y,
// stick, trigger, then the same four's proximity in another order. A Jedi's is two (seen on the radio, 2026-12-23): five touches,
// the fifth the thumb rest, then the five's proximity in the same order.
#define Q1JEDI_CHUNK_TOUCH 5
static inline void q1jedi_touches(uint8_t *record, uint32_t raw)
{
	static const uint8_t field[5] = {0, 1, 3, 2, 4}; // the record's: A/X, B/Y, trigger, stick, thumb rest
	for (int i = 0; i < 5; i++) {
		record[20 + field[i]] = raw >> i & 1;
		record[25 + field[i]] = raw >> (5 + i) & 1;
	}
}

// a device's radio type (libsyncboss' cache entry, +16): byte 0 is 1 (a controller), byte 1 its hardware
static inline int q1jedi_is_jedi(uint32_t pulsar_type)
{
	return (pulsar_type & 0xff) == 1 && ((pulsar_type >> 8) & 0xff) == Q1JEDI_HW_JEDI;
}

// trackingservice's LED model for a controller: OVR::Sensors::ControllerType 0 is LCON, 1 Jedi (libossdk's own
// table gives 4000 and 6000). The module uses 7001 for a retail Quest 2 controller; not verified here.
#define Q1JEDI_CONTROLLER_TYPE 1
#define Q1JEDI_LED_MODEL 7001

#endif
