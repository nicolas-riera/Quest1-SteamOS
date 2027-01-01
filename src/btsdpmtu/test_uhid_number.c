// An answer to a feature report goes back with the whole number of the request, also past the 255th: quest1_sdpmtu.c whole,
// over a socket pair that passes for /dev/uhid. gcc -std=gnu11 test_uhid_number.c -ldl && ./a.out
#include <stddef.h>
#include <stdio.h>

#include "quest1_sdpmtu.c"

static int device = 239; // the socket pair's minor number, of major 10

int fstat(int fd, struct stat *st)
{
	(void)fd;
	memset(st, 0, sizeof(*st));
	st->st_mode = S_IFCHR;
	st->st_rdev = makedev(10, device);
	return 0;
}

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

//! The kernel asks (type, number), bluetoothd reads it and answers as `said`: the number that the kernel gets
static uint32_t round_trip(const int s[2], uint32_t type, uint32_t number, uint32_t answer, uint32_t said)
{
	struct uhid_event ev = {.type = type};
	memcpy((uint8_t *)&ev + 4, &number, 4);
	CHECK(write(s[1], &ev, sizeof(ev)) == sizeof(ev));
	CHECK(read(s[0], &ev, sizeof(ev)) == sizeof(ev));
	memset(&ev, 0x5a, sizeof(ev));
	ev.type = answer;
	memcpy((uint8_t *)&ev + 4, &said, 4);
	const struct iovec one = {&ev, sizeof(ev)};
	CHECK(writev(s[0], &one, 1) == sizeof(ev));
	struct uhid_event got;
	CHECK(read(s[1], &got, sizeof(got)) == sizeof(got));
	CHECK(got.type == answer && !memcmp((uint8_t *)&got + 8, (uint8_t *)&ev + 8, sizeof(ev) - 8)); // the rest as it was
	memcpy(&number, (uint8_t *)&got + 4, 4);
	return number;
}

int main(void)
{
	CHECK(Q1_UHID_GET_REPORT == UHID_GET_REPORT && Q1_UHID_GET_REPORT_REPLY == UHID_GET_REPORT_REPLY);
	CHECK(Q1_UHID_SET_REPORT == UHID_SET_REPORT && Q1_UHID_SET_REPORT_REPLY == UHID_SET_REPORT_REPLY);
	CHECK(offsetof(struct uhid_event, u.get_report.id) == 4 && offsetof(struct uhid_event, u.set_report.id) == 4);
	CHECK(offsetof(struct uhid_event, u.get_report_reply.id) == 4 && offsetof(struct uhid_event, u.set_report_reply.id) == 4);
	int s[2];
	if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, s) != 0)
		return 1;
	for (uint32_t i = 1; i < 2000; i++) { // as BlueZ 5.84 answers: 8 bits
		CHECK(round_trip(s, UHID_SET_REPORT, i, UHID_SET_REPORT_REPLY, (uint8_t)i) == i);
		CHECK(round_trip(s, UHID_GET_REPORT, i, UHID_GET_REPORT_REPLY, (uint8_t)i) == i);
	}
	CHECK(round_trip(s, UHID_GET_REPORT, 0x12345678, UHID_GET_REPORT_REPLY, 0x78) == 0x12345678);
	CHECK(round_trip(s, UHID_GET_REPORT, 700, UHID_GET_REPORT_REPLY, 700) == 700); // as BlueZ 5.85 does
	CHECK(round_trip(s, UHID_GET_REPORT, 700, UHID_GET_REPORT_REPLY, 699) == 699); // a late answer to another one stays late
	CHECK(round_trip(s, UHID_GET_REPORT, 700, UHID_INPUT2, 700 & 0xff) == (700 & 0xff)); // no answer: left alone
	device = 1;
	CHECK(round_trip(s, UHID_GET_REPORT, 900, UHID_GET_REPORT_REPLY, 900 & 0xff) == (900 & 0xff)); // not /dev/uhid
	printf(fails ? "test_uhid_number: %d failure(s)\n" : "test_uhid_number: ok\n", fails);
	return fails ? 1 : 0;
}
