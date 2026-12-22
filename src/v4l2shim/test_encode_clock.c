// test_encode_clock.c: Steam's rule for dropping the hardware encoder, on the clock quest1_encode_clock.h gives it
#include <stdio.h>
#include "quest1_encode_clock.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define HZ 1000000000ull
#define MS 1000000ull

static uint64_t now = 5 * HZ;

//! One encode of ms milliseconds timed as steamui.so does; the counter after it
static int encode(struct q1_encode_clock *c, int count, unsigned ms, bool hooked)
{
	uint64_t t0 = q1_encode_read(c, now, HZ);
	now += 3 * MS; // the copy
	if (hooked)
		q1_encode_queued(c);
	now += (ms - 3) * MS;
	if (hooked)
		q1_encode_done(c);
	uint64_t t1 = q1_encode_read(c, now, HZ);
	return t1 >= t0 + 30 * MS ? count + 5 : count > 0 ? count - 1 : 0;
}

int main(void)
{
	struct q1_encode_clock c = {0};
	int n = 0;
	for (int i = 0; i < 300; i++) // one in four is late, without the library's hand: dropped
		n = encode(&c, n, i % 4 ? 17 : 45, false);
	CHECK(n >= 100);
	int plain = n;
	for (int i = 0; i < 3000 && n < 500; i++)
		n = encode(&c, n, i % 4 ? 17 : 45, false);
	CHECK(n >= 500 && plain < n);
	n = 0;
	for (int i = 0; i < 3000; i++) { // with it: never, however slow
		n = encode(&c, n, i % 2 ? 57 : 900, true);
		CHECK(n == 0);
	}
	// the reading after is the real one again, and time never goes back
	uint64_t a = q1_encode_read(&c, now, HZ);
	CHECK(a == now);
	// other readings between the queue and the bitstream (a log line's): not below them
	q1_encode_queued(&c);
	now += 80 * MS;
	uint64_t b = q1_encode_read(&c, now, HZ);
	CHECK(b == now);
	q1_encode_done(&c);
	now += MS;
	CHECK(q1_encode_read(&c, now, HZ) >= b);
	CHECK(q1_encode_read(&c, now, HZ) == now);
	// a bitstream with no raw frame queued on this thread (an encoder driven by two threads): the real time
	struct q1_encode_clock d = {0};
	q1_encode_done(&d);
	CHECK(q1_encode_read(&d, 7, HZ) == 7);
	q1_encode_queued(&d);
	q1_encode_done(&d);
	CHECK(q1_encode_read(&d, 7 + HZ, 0) == 7 + HZ); // no frequency known: left alone
	printf("ok\n");
	return 0;
}
