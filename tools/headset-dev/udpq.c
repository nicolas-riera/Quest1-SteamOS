// udpq.c PORT SECONDS OUT: how much a UDP socket holds unread, for the stall test (docs/streaming.md, "Stalls with a
// lagging game"). Reads /proc/net/udp every ~2 ms and writes, per 10 ms, the largest receive queue (bytes, the
// kernel's truesize) and drop count of the sockets with PORT as their local or remote port:
// "<CLOCK_REALTIME us of the bin> <max rx_queue> <drops>", only for bins where the queue was not empty. If vrlink reads its socket late, the datagrams wait here while its retransmit timers run.
// Read only; stops after SECONDS. Build on the headset: gcc -O2 -o udpq udpq.c. Test tool.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: %s PORT SECONDS OUT\n", argv[0]);
		return 2;
	}
	unsigned port = (unsigned)atoi(argv[1]);
	uint64_t end = now_us() + (uint64_t)atoi(argv[2]) * 1000000;
	FILE *out = fopen(argv[3], "w");
	if (!out)
		return 1;
	char line[512];
	uint64_t bin = 0;
	unsigned long maxq = 0, drops = 0;
	const struct timespec nap = {0, 2000000};
	while (now_us() < end) {
		FILE *f = fopen("/proc/net/udp", "r");
		if (!f)
			return 1;
		unsigned long q = 0, d = 0;
		while (fgets(line, sizeof line, f)) {
			unsigned lport, rport, txq, rxq;
			unsigned long dr;
			// "sl local_address rem_address st tx_queue:rx_queue tr:tm->when retrnsmt uid timeout inode ref pointer drops"
			if (sscanf(line, " %*d: %*x:%x %*x:%x %*x %x:%x %*x:%*x %*x %*u %*u %*u %*u %*x %lu", &lport, &rport, &txq,
				   &rxq, &dr) == 5 &&
			    (lport == port || rport == port)) {
				q += rxq;
				d += dr;
			}
		}
		fclose(f);
		uint64_t t = now_us(), b = t / 10000 * 10000;
		if (b != bin) {
			if (maxq)
				fprintf(out, "%llu %lu %lu\n", (unsigned long long)bin, maxq, drops);
			bin = b;
			maxq = 0;
		}
		if (q > maxq)
			maxq = q;
		drops = d;
		nanosleep(&nap, NULL);
	}
	fclose(out);
	return 0;
}
