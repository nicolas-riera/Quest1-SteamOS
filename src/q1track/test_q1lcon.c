// Quest 1 controllers with any firmware (q1lcon.h, and q1jedi.c's use of it): an old packet with the new headers, packets that make no
// sense left out, the version check's answers, and what is told. Meta's own functions are made up here; the same packets through Meta's
// real decoders gave the same records (docs/controllers-native.md, section 11).
#define _GNU_SOURCE
#include <assert.h>

#include <sys/socket.h>
#include <sys/un.h>
#define sendto(s, line, n, flags, to, size) log_line(line, n, flags, to)
static long log_line(const char *line, unsigned long n, int flags, const struct sockaddr *to);
#include "q1jedi.c"
#undef sendto

static uint8_t got[128], dev[0x4a8];
static uint32_t got_len;
static int processed, meta, check_calls, check_says;
static const uint8_t *got_log;

static void fake_process(void *h, void *d, const uint8_t *packet, const uint8_t *log, const uint8_t *chunks, uint32_t len, const void *cb)
{
	(void)h, (void)d, (void)packet;
	assert(cb == g_lcon_callbacks && len >= 4 && len - 4 <= Q1LCON_ROOM);
	processed++, got_log = log, got_len = len - 4;
	memcpy(got, chunks, got_len);
}

static void fake_lcon(void *h, void *d, const uint8_t *packet, uint32_t len)
{
	(void)h, (void)d, (void)packet, (void)len;
	meta++;
}

static int fake_check(void *d)
{
	(void)d;
	check_calls++;
	return check_says;
}

static char told[8][160];
static int tells;
// as device/fakelogd.py reads a line: 11 bytes, the priority, the tag, the words
static long log_line(const char *line, unsigned long n, int flags, const struct sockaddr *to)
{
	assert(to->sa_family == AF_UNIX && flags == MSG_DONTWAIT && tells < 8);
	assert(line[11] >= 4 && !strcmp(line + 12, "SyncBossHAL") && !line[n - 1] && strlen(line + 24) == n - 25);
	strcpy(told[tells++], line + 24);
	return (long)n;
}

static void controller(int major, int minor, int patch, uint32_t state)
{
	const uint32_t id = 0x11111111, type = 0x1101;
	memset(dev, 0, sizeof(dev));
	memcpy(dev, &state, 4), memcpy(dev + Q1LCON_DEV_ID, &id, 4), memcpy(dev + Q1LCON_DEV_TYPE, &type, 4);
	dev[Q1LCON_DEV_FW] = (uint8_t)major, dev[Q1LCON_DEV_FW + 1] = (uint8_t)minor, dev[Q1LCON_DEV_FW + 2] = (uint8_t)patch;
}

static void radio(const uint8_t *chunks, uint32_t n, int reg)
{
	uint8_t packet[0x80] = {0};
	packet[0x12] = (uint8_t)reg;
	memcpy(packet + 0x17, chunks, n);
	processed = meta = 0;
	lcon_notify(0, dev, packet, 0x17 + n);
}

int main(void)
{
	// an old controller's: battery 60 %, IMU, stick, trigger and grip, buttons, touches, state, levels
	uint8_t old[64], want[96], out[Q1LCON_ROOM];
	uint32_t n = 0, w = 0;
	for (uint32_t t = 0; t < 8; t++) {
		const uint32_t len = q1lcon_need[t];
		old[n++] = (uint8_t)(len << 3 | t);
		want[w++] = (uint8_t)(len << 5 | t), want[w++] = (uint8_t)(0x80 | len >> 3);
		for (uint32_t i = 0; i < len; i++)
			old[n++] = want[w++] = (uint8_t)(t * 16 + i);
	}
	assert(n == 41 && q1lcon_rewrite(old, n, out) == w && w == 49 && !memcmp(out, want, w));
	assert(!q1lcon_sound(want, 32) && q1lcon_sound(want, 43)); // cut inside a piece: no; up to one's end: yes
	assert(!q1lcon_sound(old, n));                                        // an old packet is not taken for a new one
	assert(want[3] == 0x41 && want[4] == 0x82);                           // the IMU's header, 0x8241

	// the largest an old packet can grow to, and lengths that lie
	uint8_t many[Q1LCON_CHUNKS_MAX], bad[] = {18 << 3 | 1, 1, 2, 3}, small[] = {2 << 3 | 1, 9, 9, 1 << 3 | 4, 5};
	for (unsigned i = 0; i < sizeof(many); i++)
		many[i] = i % 2 ? 0x03 : 1 << 3 | 4;
	assert(q1lcon_rewrite(many, sizeof(many), out) == Q1LCON_ROOM);
	assert(q1lcon_rewrite(bad, sizeof(bad), out) == 0);     // longer than the packet: left out
	assert(q1lcon_rewrite(small, sizeof(small), out) == 3); // an IMU piece of 2 bytes left out, the buttons kept
	assert(out[0] == 0x24 && out[1] == 0x80 && out[2] == 5);
	assert(q1lcon_rewrite(old, Q1LCON_CHUNKS_MAX + 1, out) == 0);

	// which ones: those of Meta's packages (docs/meta-update.md)
	const struct q1lcon_version asked = {1, 17, 2};
	const struct { struct q1lcon_version v; int fits, one; } known[] = {{{1, 10, 5}, 0, 1}, {{1, 12, 1}, 0, 1}, {{1, 14, 1}, 0, 1}, {{1, 14, 2}, 0, 1},
		{{1, 16, 1}, 0, 0}, {{1, 17, 1}, 0, 0}, {{1, 17, 2}, 1, 0}, {{1, 17, 3}, 1, 0}, {{1, 18, 0}, 0, 0}, {{2, 17, 2}, 0, 0}};
	for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); i++)
		assert(q1lcon_fits(known[i].v, asked) == known[i].fits && q1lcon_one_byte(known[i].v) == known[i].one);

	// Meta's library, or another build of it
	static uint8_t base[Q1LCON_CODE_ANY + 16], lcon[Q1JEDI_ENTRY_SIZE], entry[Q1JEDI_ENTRY_SIZE];
	const uint64_t version = (uint64_t)(uintptr_t)"\1\21\2";
	memcpy(base + Q1LCON_CODE_FW, &q1lcon_code_fw, 4), memcpy(base + Q1LCON_CODE_ANY, q1lcon_code_any, 16);
	memcpy(lcon + Q1LCON_ENTRY_FW, &version, 8);
	assert(q1lcon_known(base, lcon));
	base[Q1LCON_CODE_FW] ^= 1, assert(!q1lcon_known(base, lcon)), base[Q1LCON_CODE_FW] ^= 1;
	base[Q1LCON_CODE_ANY + 12] ^= 1, assert(!q1lcon_known(base, lcon)), base[Q1LCON_CODE_ANY + 12] ^= 1;
	lcon[0x90] = 1, assert(!q1lcon_known(base, lcon)), lcon[0x90] = 0;
	q1lcon_entry(entry, sizeof(entry), lcon, 0x1122334455667788ull);
	for (int i = 0; i < Q1JEDI_ENTRY_SIZE; i++)
		assert(i == 0x90 ? entry[i] == 1 : i >= 0x88 && i < 0x90 ? 1 : entry[i] == lcon[i]);
	assert(q1jedi_u64(entry + 0x88) == 0x1122334455667788ull);

	// the radio handler
	g_process = fake_process, g_lcon = fake_lcon, g_up_to_date = fake_check;
	g_lcon_callbacks = lcon, g_asked = asked, g_any_firmware = 1;
	controller(1, 17, 2, 3);
	radio(want, 43, 1), assert(meta == 1 && !processed); // Meta's version: as it came, whatever is in it
	radio(old, n, 1), assert(meta == 1 && !processed);
	controller(1, 14, 2, 3);
	radio(old, n, 1), assert(!meta && processed == 1 && !got_log && got_len == w && !memcmp(got, want, w));
	radio(old, n, 0), assert(!meta && !processed);
	controller(1, 16, 1, 3);
	radio(want, 43, 1), assert(meta == 1 && !processed);
	assert(!tells);

	// packets that make no sense: nothing of them goes on, it is told once, and once more when they do again
	for (int i = 0; i < 2 * Q1LCON_LOST; i++)
		radio(old, n, 1), assert(!meta && !processed);
	assert(tells == 1 && !strcmp(told[0], "Controller 11111111xxxxxxxx firmware version mismatch.  Expected: 1.17.2, Actual: 1.16.1"));
	radio(want, 43, 1), radio(want, 43, 1);
	assert(tells == 2 && !strcmp(told[1], "Controller 11111111xxxxxxxx version mismatch ignored."));

	// the version check: Meta's answer once a controller was read; "no" for another version while it is read (a missing register is no
	// fault then); a Jedi yes
	check_says = 1;
	controller(1, 14, 2, 3), assert(up_to_date(dev) == 1);
	controller(1, 14, 2, 1), assert(up_to_date(dev) == 0);
	controller(1, 17, 2, 1), assert(up_to_date(dev) == 1);
	check_says = 0;
	controller(1, 17, 2, 3), assert(up_to_date(dev) == 0 && check_calls == 4);
	dev[Q1LCON_DEV_TYPE + 1] = Q1JEDI_HW_JEDI, assert(up_to_date(dev) == 1 && check_calls == 4);
	g_any_firmware = 0, check_says = 1;
	controller(1, 14, 2, 1), assert(up_to_date(dev) == 1);
	// and an update of a firmware is refused, whoever asks
	assert(syncboss_input_update_firmware() == -1);
	puts("q1lcon: ok");
	return 0;
}
