// quest1_dead_link.h: a link whose network is gone is asked a few hundred times a second instead of 250,000, any other never waits.
#include "quest1_dead_link.h"

#include <stdio.h>

static int failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failed = 1; } } while (0)

int main(void)
{
	unsigned n = 0;
	for (int i = 0; i < 4; i++) // a bad moment
		CHECK(q1_dead_link_wait(&n, -1, ENETUNREACH) == 0);
	CHECK(q1_dead_link_wait(&n, 700, 0) == 0 && n == 0);
	// a second of a link that is gone
	unsigned us = 0, sent = 0;
	for (; us < 1000000; sent++)
		us += q1_dead_link_wait(&n, -1, sent & 1 ? ENETDOWN : EHOSTUNREACH);
	CHECK(sent > 100 && sent < 400);
	CHECK(q1_dead_link_wait(&n, -1, ENETUNREACH) == 5000);
	CHECK(q1_dead_link_wait(&n, 1, ENETUNREACH) == 0); // it is back: errno is an old one's
	CHECK(q1_dead_link_wait(&n, -1, ENETUNREACH) == 0);
	// a full socket buffer, a signal: vrlink's own business
	for (int i = 0; i < 50; i++)
		CHECK(q1_dead_link_wait(&n, -1, i & 1 ? EAGAIN : EINTR) == 0);
	if (!failed)
		printf("ok: %u datagrams a second to a link that is gone\n", sent);
	return failed;
}
