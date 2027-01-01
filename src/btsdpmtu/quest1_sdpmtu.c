// quest1_sdpmtu.so, preloaded into bluetoothd (device/holo-bluetooth.sh): its SDP client channels ask for a large
// receive MTU before they connect.
//
// Why (2026-12-18, docs/bluetooth.md "SDP and the WMR controllers"): after pairing, BlueZ reads the device's
// service records over an L2CAP channel with the default MTU, 672. A Windows Mixed Reality controller's records are
// 981 bytes: it answers in two parts, and right after pairing it never answered the second part (in normal use it
// also missed it now and then). BlueZ kept a cut HID record (the controller never worked, or looped connecting) or
// went on with a controller that no longer answered. Windows asks for a larger MTU and gets the 981 bytes in one
// answer (HCI capture of a Windows pairing); with an MTU of 1024 the controller answered in one part 3 times of 3.
// BlueZ has the same thing as a flag (SDP_LARGE_MTU, 65535), which its service browse does not use.
//
// And a HID output report that finds the link's queue full is dropped (2026-12-23, "A controller lost while the headset
// looks for others"): BlueZ takes the whole device away for it (uhid_disconnect) but leaves its connection up, so the
// controller stayed "connected" and dead until it was turned off. A flash, a rumble or a light that is lost is nothing.
//
// And an answer to a controller's feature report goes back with the whole number of the request (2027-01-01,
// "A Steam Controller that stopped"): the kernel counts them with 32 bits, BlueZ 5.84 keeps 8. From the 256th on no answer
// was taken, each request waited its 5 s, and hidraw lets nobody in meanwhile: Steam got no input any more. uhid asks a
// device one thing at a time, so the number is the last one read from that descriptor. BlueZ 5.85 has it right: with it
// this does nothing, and can go.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <linux/uhid.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include "quest1_sdpmtu.h"

#define Q1_SOL_L2CAP 6
#define Q1_L2CAP_OPTIONS 0x01

typedef int (*connect_fn)(int, const struct sockaddr *, socklen_t);
typedef ssize_t (*writev_fn)(int, const struct iovec *, int);
typedef ssize_t (*read_fn)(int, void *, size_t);
typedef ssize_t (*read_chk_fn)(int, void *, size_t, size_t);

#define Q1_MAX_FD 1024
static uint32_t asked[Q1_MAX_FD]; //!< by descriptor of /dev/uhid: the last request's number

static int is_uhid(int fd)
{
	struct stat st;
	return fd >= 0 && fd < Q1_MAX_FD && fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) && major(st.st_rdev) == 10 &&
	       minor(st.st_rdev) == 239; // UHID_MINOR (linux/miscdevice.h, not in the headers for programs)
}

static void was_read(int fd, const void *buf, size_t len, ssize_t n)
{
	uint32_t number;
	if (len == sizeof(struct uhid_event) && n >= 8 && q1_uhid_asked(buf, &number) && is_uhid(fd))
		asked[fd] = number;
}

__attribute__((visibility("default"))) ssize_t read(int fd, void *buf, size_t len)
{
	static read_fn real;
	if (!real)
		real = (read_fn)dlsym(RTLD_NEXT, "read");
	const ssize_t n = real(fd, buf, len);
	was_read(fd, buf, len, n);
	return n;
}

//! What glibc's headers make of a read() into a buffer whose size the compiler knows
__attribute__((visibility("default"))) ssize_t __read_chk(int fd, void *buf, size_t len, size_t size)
{
	static read_chk_fn real;
	if (!real)
		real = (read_chk_fn)dlsym(RTLD_NEXT, "__read_chk");
	const ssize_t n = real(fd, buf, len, size);
	was_read(fd, buf, len, n);
	return n;
}

__attribute__((visibility("default"))) int connect(int fd, const struct sockaddr *addr, socklen_t len)
{
	static connect_fn real;
	if (!real)
		real = (connect_fn)dlsym(RTLD_NEXT, "connect");
	int protocol = -1;
	socklen_t pl = sizeof(protocol);
	if (addr && addr->sa_family == Q1_AF_BLUETOOTH &&
	    getsockopt(fd, SOL_SOCKET, SO_PROTOCOL, &protocol, &pl) == 0 && q1_is_sdp_connect(addr, len, protocol)) {
		uint8_t opts[12];
		socklen_t ol = sizeof(opts);
		if (getsockopt(fd, Q1_SOL_L2CAP, Q1_L2CAP_OPTIONS, opts, &ol) == 0 && ol >= 8 &&
		    q1_raise_imtu(opts, Q1_SDP_IMTU))
			setsockopt(fd, Q1_SOL_L2CAP, Q1_L2CAP_OPTIONS, opts, ol);
	}
	return real(fd, addr, len);
}

__attribute__((visibility("default"))) ssize_t writev(int fd, const struct iovec *iov, int parts)
{
	static writev_fn real;
	if (!real)
		real = (writev_fn)dlsym(RTLD_NEXT, "writev");
	if (parts == 1 && iov[0].iov_len == sizeof(struct uhid_event) && is_uhid(fd) &&
	    q1_uhid_cut(iov[0].iov_base, asked[fd])) {
		struct uhid_event whole;
		memcpy(&whole, iov[0].iov_base, sizeof(whole));
		memcpy((uint8_t *)&whole + 4, &asked[fd], 4);
		const struct iovec one = {&whole, sizeof(whole)};
		return real(fd, &one, 1);
	}
	const ssize_t n = real(fd, iov, parts);
	if (n >= 0 || errno != EAGAIN || !q1_is_hid_output(iov, parts))
		return n;
	int domain = -1;
	socklen_t dl = sizeof(domain);
	if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &dl) != 0 || domain != Q1_AF_BLUETOOTH) {
		errno = EAGAIN;
		return n;
	}
	return (ssize_t)(iov[0].iov_len + iov[1].iov_len);
}
