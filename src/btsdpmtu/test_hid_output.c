// A HID output report that finds the link's queue full must not cost the controller: quest1_sdpmtu.c whole, over a socket
// pair that nobody reads. gcc -std=gnu11 test_hid_output.c -ldl && ./a.out
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include "quest1_sdpmtu.c"

static int domain_said = Q1_AF_BLUETOOTH;

// the socket pair passes for a Bluetooth socket
int getsockopt(int fd, int level, int name, void *value, socklen_t *len)
{
	(void)fd, (void)level, (void)len;
	if (name != SO_DOMAIN)
		return -1;
	*(int *)value = domain_said;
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

static ssize_t send_report(int fd, uint8_t header)
{
	uint8_t report[12] = {0x03};
	struct iovec iov[2] = {{&header, 1}, {report, sizeof(report)}};
	return writev(fd, iov, 2);
}

int main(void)
{
	int s[2];
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, s) != 0)
		return 1;
	const uint8_t header = 0;
	const struct iovec one = {(void *)&header, 1};
	int sent = 0;
	while (writev(s[0], &one, 1) == 1 && sent < 1000000)
		sent++;
	CHECK(sent < 1000000 && errno == EAGAIN); // full, and said so for what is not an output report
	for (int i = 0; i < 1000; i++)
		CHECK(send_report(s[0], 0xa2) == 13); // dropped, and BlueZ goes on
	errno = 0;
	CHECK(send_report(s[0], 0x52) == -1 && errno == EAGAIN); // SET_REPORT: its failure is answered, left alone
	domain_said = AF_UNIX;
	errno = 0;
	CHECK(send_report(s[0], 0xa2) == -1 && errno == EAGAIN); // not Bluetooth
	domain_said = Q1_AF_BLUETOOTH;
	int left = 0;
	uint8_t got[16];
	while (read(s[1], got, sizeof(got)) == 1)
		left++;
	CHECK(left == sent); // nothing else went in
	CHECK(send_report(s[0], 0xa2) == 13 && read(s[1], got, sizeof(got)) == 13 && got[0] == 0xa2 && got[1] == 0x03);
	close(s[1]);
	errno = 0;
	CHECK(send_report(s[0], 0xa2) == -1 && errno == EPIPE); // a link that is gone is said gone
	printf(fails ? "test_hid_output: %d failure(s)\n" : "test_hid_output: ok\n", fails);
	return fails ? 1 : 0;
}
