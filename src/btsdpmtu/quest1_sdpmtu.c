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
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <sys/socket.h>

#include "quest1_sdpmtu.h"

#define Q1_SOL_L2CAP 6
#define Q1_L2CAP_OPTIONS 0x01

typedef int (*connect_fn)(int, const struct sockaddr *, socklen_t);
typedef ssize_t (*writev_fn)(int, const struct iovec *, int);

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
