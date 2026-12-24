// quest1_dead_link.h: vrlink's datagrams that the kernel refuses because their network is gone (quest1_vrlink.c, sendto and send).
//
// vrlink keeps a link for each network the PC was seen on, with a thread each (RXT<address>), and asks a link that is gone for an answer again
// at once, for ever: with the USB cable's network down the kernel refused 250,000 datagrams a second, and the thread took half of one of the
// three big cores that SteamVR, the stream and Steam share (2026-12-24). A refusal after four others in a row waits: 1 ms, then 5. A link
// that comes back is used at the next one, and one bad moment of a link costs nothing.
#pragma once

#include <errno.h>
#include <sys/types.h>

#ifndef EHOSTDOWN // (Windows, where the test runs too)
#define EHOSTDOWN 112
#endif

//! After a send that gave r (errno e): how long to wait, us. *refused: the thread's refusals in a row
static inline unsigned q1_dead_link_wait(unsigned *refused, ssize_t r, int e)
{
	if (r >= 0 || (e != ENETUNREACH && e != ENETDOWN && e != EHOSTUNREACH && e != EHOSTDOWN)) {
		*refused = 0;
		return 0;
	}
	if (*refused < 1000)
		++*refused;
	return *refused <= 4 ? 0 : *refused < 100 ? 1000 : 5000;
}
