// q1lcon.h: Quest 1 Touch controllers ("LCON") whose firmware is not the one Meta's library was built for (issue #267). libq1jedi
// (q1jedi.c) uses it in the sensors HAL; docs/controllers-native.md, section 11, has what was read and where.
//
// Meta's libsyncboss drops all the data of such a controller. Its own switch (SYNCBOSS_DISABLE_FW_VERSION_CHECK) is not the way: it
// skips the check of the SyncBoss chip's firmware too, and the library then reads an old controller's packets with the wrong format.
//  - Firmware 1.10.5 to 1.14.2 (Horizon OS v3 to v32) puts one byte before each piece of data: the type in 3 bits, the length in 5.
//  - Since 1.16.1 (v33) it is two: the type in 5 bits, the length in 7, which part of a longer piece it is in 3, "the last part" in 1.
// The pieces themselves are the same: each of Meta's libraries reads the same bytes of them. So an old packet is rewritten with the new
// headers and Meta's decoder does the rest. Nothing here writes to a controller, and no version is told to it.
#ifndef Q1LCON_H
#define Q1LCON_H

#include <stdint.h>
#include <string.h>

// libsyncboss' cache of a controller (Quest 1 build 49845030443200410): what its answer to the version check is made from
#define Q1LCON_DEV_STATE 0 // u32: 3 once all of the controller was read
#define Q1LCON_DEV_READY 3
#define Q1LCON_DEV_ID 0xc     // u32: the upper half of its id, the one the logs show
#define Q1LCON_DEV_TYPE 0x10  // u32: its radio type
#define Q1LCON_DEV_FW 0x3f2   // u8 major, u8 minor, u16 patch (unaligned)
#define Q1LCON_ENTRY_FW 0x10  // in a type entry: pointer to the version asked for, the same four bytes
#define Q1LCON_ENTRY_ANY 0x90 // u8: Meta's own "another version will do" for a type (0 for LCON); read by the version check alone

// Two places of the version check itself (q1jedi.h has its address): where it reads the controller's version, and that flag
#define Q1LCON_CODE_FW 0x12194   // ldrb w8, [x20, #0x3f2]
#define Q1LCON_CODE_ANY 0x12444  // ldrb w8, [x19, #0x90] ; cmp w8, #0 ; cset w8, ne ; orr w0, w22, w8
static const uint32_t q1lcon_code_fw = 0x394fca88, q1lcon_code_any[4] = {0x39424268, 0x7100011f, 0x1a9f07e8, 0x2a0802c0};

struct q1lcon_version {
	uint8_t major, minor;
	uint16_t patch;
};

static inline struct q1lcon_version q1lcon_version(const uint8_t *p)
{
	return (struct q1lcon_version){p[0], p[1], (uint16_t)(p[2] | p[3] << 8)};
}

// 1 when the loaded library at `base` is the one this was read in, with its LCON entry at `lcon` as Meta made it
static inline int q1lcon_known(const uint8_t *base, const uint8_t *lcon)
{
	uint64_t asked;
	memcpy(&asked, lcon + Q1LCON_ENTRY_FW, sizeof(asked));
	return !memcmp(base + Q1LCON_CODE_FW, &q1lcon_code_fw, 4) && !memcmp(base + Q1LCON_CODE_ANY, q1lcon_code_any, 16) &&
	       asked && !lcon[Q1LCON_ENTRY_ANY];
}

// as Meta's check: the same major and minor, and no older patch
static inline int q1lcon_fits(struct q1lcon_version v, struct q1lcon_version asked)
{
	return v.major == asked.major && v.minor == asked.minor && v.patch >= asked.patch;
}

// The one-byte headers. 1.15 is in none of Meta's packages: q1lcon_rewrite and q1lcon_sound refuse what is not in the format they expect.
static inline int q1lcon_one_byte(struct q1lcon_version v) { return v.major < 1 || (v.major == 1 && v.minor < 16); }

// What Meta's decoder reads of a piece of each type, whatever length it says: battery, IMU, stick, trigger and grip, buttons, touches,
// state, the touch sensors' levels; ADC, two unknown ones, another unknown one
static const uint8_t q1lcon_need[12] = {1, 18, 4, 3, 1, 1, 1, 4, 10, 16, 4, 32};

#define Q1LCON_CHUNKS_MAX 0x30 // what a packet holds of them: 0x34 bytes less the 4 of the controller's own log
#define Q1LCON_ROOM (Q1LCON_CHUNKS_MAX * 3 / 2)

// An old packet's pieces with the new headers, into out (Q1LCON_ROOM bytes). The bytes written; 0: nothing to read in it.
static inline uint32_t q1lcon_rewrite(const uint8_t *in, uint32_t n, uint8_t *out)
{
	uint32_t made = 0;
	if (n > Q1LCON_CHUNKS_MAX)
		return 0;
	for (uint32_t at = 0; at + 1 < n;) { // (Meta's: a last byte alone is no piece)
		const uint32_t type = in[at] & 7, len = in[at] >> 3;
		if (at + 1 + len > n)
			break;
		if (len >= q1lcon_need[type]) {
			const uint32_t head = 0x8000 | len << 5 | type;
			out[made] = (uint8_t)head, out[made + 1] = (uint8_t)(head >> 8);
			memcpy(out + made + 2, in + at + 1, len);
			made += 2 + len;
		}
		at += 1 + len;
	}
	return made;
}

// Whether a packet of a version that Meta's library does not know is in the format it reads: every piece of a known type, long enough
// and inside the packet. Parts of a longer piece pass: its decoder puts them together.
static inline int q1lcon_sound(const uint8_t *in, uint32_t n)
{
	uint32_t at = 0;
	if (n > Q1LCON_CHUNKS_MAX)
		return 0;
	while (at + 2 < n) {
		const uint32_t head = in[at] | in[at + 1] << 8, type = head & 31, len = head >> 5 & 0x7f;
		if (type >= sizeof(q1lcon_need) || at + 2 + len > n || (head >> 12 == 8 && len < q1lcon_need[type]))
			return 0;
		at += 2 + len;
	}
	return at > 0;
}

// The LCON entry with another radio handler, and any version taken. Meta's check still names the version in its log, then says "version
// mismatch ignored": device/fakelogd.py reads both.
static inline void q1lcon_entry(uint8_t *entry, uint32_t size, const uint8_t *lcon, uint64_t notify)
{
	memcpy(entry, lcon, size);
	entry[Q1LCON_ENTRY_ANY] = 1;
	memcpy(entry + 0x88, &notify, sizeof(notify));
}

// A controller whose packets make no sense is told as one with too old a firmware, as before: after this many in a row (a second or two)
#define Q1LCON_LOST 500
struct q1lcon_told {
	uint32_t id, lost;
	int told;
};

// Its last packet could be read or not: 1 when it is time to say that it can not be, -1 when it can be again, else 0
static inline int q1lcon_news(struct q1lcon_told *t, int read)
{
	if (read) {
		const int news = t->told ? -1 : 0;
		t->lost = 0, t->told = 0;
		return news;
	}
	if (t->told || ++t->lost < Q1LCON_LOST)
		return 0;
	t->told = 1;
	return 1;
}

#endif
