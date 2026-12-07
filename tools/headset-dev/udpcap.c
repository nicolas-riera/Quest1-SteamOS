// udpcap.c IFACE PORT SECONDS OUT [HEADERS [SENT [RECEIVED]]]: the stream's UDP traffic on one interface, both ways,
// for the stall test (docs/streaming.md, "Stalls with a lagging game"). Each datagram sent from or to PORT the headset
// SENDS is a line "O <us> <udp payload bytes>"; datagrams RECEIVED are counted per 5 ms: "I <us of the bin>
// <datagrams> <bytes>".
// Times are CLOCK_REALTIME in microseconds, as the stall records and the PC's logs can be matched by the time of day.
// HEADERS: also every received datagram, binary, 26 bytes each: its time (u64 us), its UDP payload length (u16) and the
// payload's first 16 bytes (vrlink's are clear: a u16 sequence number, then after the nonce the message type, the
// frame number and the packet's place in the frame).
// SENT: every datagram the headset sends, binary: its time (u64 us), its UDP payload length (u16), then the payload
// itself, whole up to 1,400 bytes (vrlink puts several messages in one datagram: its acknowledgements, type 04 0f,
// can follow others; its retransmit requests are type 04 05).
// RECEIVED: the same for every datagram received (~20 MB/s at 160 Mbit/s: a few seconds at a time).
// Read only (an AF_PACKET socket sees copies); stops after SECONDS. Build on the headset: gcc -O2 -o udpcap udpcap.c
// Run as root. Test tool.
#include <arpa/inet.h>
#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netinet/ip.h>
#include <netinet/udp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int main(int argc, char **argv)
{
	if (argc < 5) {
		fprintf(stderr, "usage: %s IFACE PORT SECONDS OUT [HEADERS [SENT]]\n", argv[0]);
		return 2;
	}
	int port = atoi(argv[2]);
	uint64_t end = now_us() + (uint64_t)atoi(argv[3]) * 1000000;
	FILE *out = fopen(argv[4], "w");
	if (!out)
		return 1;
	FILE *hdr = argc > 5 ? fopen(argv[5], "w") : NULL, *sent = argc > 6 ? fopen(argv[6], "w") : NULL,
	     *rcvd = argc > 7 ? fopen(argv[7], "w") : NULL;
	// ETH_P_ALL: a socket bound to one protocol gets the received packets only, not the sent ones (dev_queue_xmit_nit
	// feeds ptype_all); SOCK_DGRAM: the IP header first, the link header stripped
	int s = socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
	if (s < 0) {
		perror("socket");
		return 1;
	}
	struct sockaddr_ll sl = {.sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_ALL),
				 .sll_ifindex = (int)if_nametoindex(argv[1])};
	if (!sl.sll_ifindex || bind(s, (struct sockaddr *)&sl, sizeof sl) < 0) {
		perror("bind");
		return 1;
	}
	int big = 8 << 20;
	setsockopt(s, SOL_SOCKET, SO_RCVBUFFORCE, &big, sizeof big);
	struct timeval tv = {0, 100000};
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	unsigned char buf[1500];
	uint64_t bin = 0, bin_n = 0, bin_bytes = 0;
	for (;;) {
		struct sockaddr_ll from;
		socklen_t fl = sizeof from;
		ssize_t n = recvfrom(s, buf, sizeof buf, MSG_TRUNC, (struct sockaddr *)&from, &fl);
		uint64_t t = now_us();
		if (t >= end)
			break;
		if (n < (ssize_t)(sizeof(struct iphdr) + sizeof(struct udphdr)) || from.sll_protocol != htons(ETH_P_IP))
			continue;
		struct iphdr *ip = (struct iphdr *)buf;
		if (ip->protocol != IPPROTO_UDP || ip->ihl * 4 + sizeof(struct udphdr) > (size_t)n)
			continue;
		struct udphdr *u = (struct udphdr *)(buf + ip->ihl * 4);
		if (ntohs(u->source) != port && ntohs(u->dest) != port)
			continue;
		unsigned len = ntohs(u->len) - 8;
		size_t at = ip->ihl * 4 + sizeof(struct udphdr), have = n > (ssize_t)at ? (size_t)n - at : 0;
		uint16_t l16 = (uint16_t)len;
		if (from.sll_pkttype == PACKET_OUTGOING) {
			fprintf(out, "O %llu %u\n", (unsigned long long)t, len);
			if (sent) {
				// the length written is what follows, so a reader can walk the records
				size_t keep = have < 1400 ? have : 1400;
				uint16_t k16 = (uint16_t)keep;
				fwrite(&t, 8, 1, sent);
				fwrite(&k16, 2, 1, sent);
				fwrite(buf + at, 1, keep, sent);
			}
		} else {
			if (rcvd) {
				size_t keep = have < 1400 ? have : 1400;
				uint16_t k16 = (uint16_t)keep;
				fwrite(&t, 8, 1, rcvd);
				fwrite(&k16, 2, 1, rcvd);
				fwrite(buf + at, 1, keep, rcvd);
			}
			if (hdr) {
				unsigned char rec[26] = {0};
				memcpy(rec, &t, 8);
				memcpy(rec + 8, &l16, 2);
				memcpy(rec + 10, buf + at, have < 16 ? have : 16);
				fwrite(rec, 1, sizeof rec, hdr);
			}
			uint64_t b = t / 5000 * 5000;
			if (b != bin && bin_n) {
				fprintf(out, "I %llu %llu %llu\n", (unsigned long long)bin, (unsigned long long)bin_n,
					(unsigned long long)bin_bytes);
				bin_n = bin_bytes = 0;
			}
			bin = b;
			bin_n++;
			bin_bytes += len;
		}
	}
	fclose(out);
	if (hdr)
		fclose(hdr);
	if (sent)
		fclose(sent);
	if (rcvd)
		fclose(rcvd);
	return 0;
}
