// Unit test of quest1_sdpmtu.h. gcc -std=gnu11 test_sdpmtu.c && ./a.out
#include <stdio.h>

#include "quest1_sdpmtu.h"

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

int main(void)
{
	// struct sockaddr_l2: family 31, psm (le16), bdaddr, cid, bdaddr type
	uint8_t sdp[14] = {31, 0, 0x01, 0x00, 1, 2, 3, 4, 5, 6, 0, 0, 0, 0};
	uint8_t hid[14] = {31, 0, 0x11, 0x00, 1, 2, 3, 4, 5, 6, 0, 0, 0, 0};
	uint8_t inet[16] = {2, 0, 0x01, 0x00};
	CHECK(q1_is_sdp_connect(sdp, sizeof(sdp), 0));
	CHECK(!q1_is_sdp_connect(hid, sizeof(hid), 0));   // HID control: left alone
	CHECK(!q1_is_sdp_connect(sdp, sizeof(sdp), 1));   // not an L2CAP socket
	CHECK(!q1_is_sdp_connect(inet, sizeof(inet), 0)); // AF_INET, port 256
	CHECK(!q1_is_sdp_connect(sdp, 2, 0));
	CHECK(!q1_is_sdp_connect(0, 14, 0));
	// l2cap_options: omtu 672, imtu 672 -> imtu 65535; omtu untouched
	uint8_t o[12] = {0xa0, 0x02, 0xa0, 0x02, 0xff, 0xff, 0, 0, 0, 0, 0, 0};
	CHECK(q1_raise_imtu(o, 65535) && o[2] == 0xff && o[3] == 0xff && o[0] == 0xa0 && o[1] == 0x02);
	CHECK(!q1_raise_imtu(o, 1024)); // never lowered
	printf(fails ? "test_sdpmtu: %d failure(s)\n" : "test_sdpmtu: ok\n", fails);
	return fails ? 1 : 0;
}
