// The headset's USB network unplugged while packets are on their way, in a virtual machine with the headset's kernel: /init of a RAM disk.
// Its gadget port is the kernel's dummy_hcd, both ends of a cable; nothing reads what the network sends, so its packets are in flight.
// Built and run by unplug.sh. Without kernel/ether-unplug.patch the first time is the last (issue #269).
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <net/if.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define G "/sys/kernel/config/usb_gadget/g"
static void put(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0 || write(fd, s, strlen(s)) < 0)
		printf("%s: %m\n", path);
	close(fd);
}
static void done(void) { fflush(stdout); sleep(1); reboot(RB_POWER_OFF); for (;;) pause(); }

int main(void)
{
	mkdir("/proc", 0755), mkdir("/sys", 0755), mkdir("/dev", 0755);
	mount("p", "/proc", "proc", 0, 0), mount("s", "/sys", "sysfs", 0, 0), mount("d", "/dev", "devtmpfs", 0, 0);
	int c = open("/dev/console", O_RDWR);
	dup2(c, 0), dup2(c, 1), dup2(c, 2), setvbuf(stdout, 0, _IOLBF, 0);
	mount("c", "/sys/kernel/config", "configfs", 0, 0);
	mkdir(G, 0755), put(G "/idVendor", "0x1d6b"), put(G "/idProduct", "0x0104");
	mkdir(G "/configs/c.1", 0755), mkdir(G "/functions/ncm.usb0", 0755);
	symlink(G "/functions/ncm.usb0", G "/configs/c.1/ncm.usb0");
	for (int i = 0; i < 30; i++) {
		put(G "/UDC", "dummy_udc.0");
		int ok = 0;
		for (int t = 0; t < 100 && !ok; t++) { // the host's end: the data interface on, as a PC's driver does
			usleep(50000);
			for (int n = 2; n < 120 && !ok; n++) {
				char p[64];
				snprintf(p, sizeof(p), "/dev/bus/usb/001/%03d", n);
				int fd = open(p, O_RDWR);
				if (fd < 0)
					continue;
				struct usbdevfs_setinterface a = {.interface = 1, .altsetting = 1};
				unsigned one = 1;
				ioctl(fd, USBDEVFS_CLAIMINTERFACE, &one);
				ok = !ioctl(fd, USBDEVFS_SETINTERFACE, &a);
				if (ok)
					dup2(fd, 50);
				close(fd);
			}
		}
		if (!ok)
			printf("the host's end never came\n"), done();
		int s = socket(AF_INET, SOCK_DGRAM, 0), yes = 1;
		struct ifreq r = {.ifr_name = "usb0"};
		struct sockaddr_in *a = (void *)&r.ifr_addr;
		a->sin_family = AF_INET, a->sin_addr.s_addr = inet_addr("10.9.0.1");
		if (ioctl(s, SIOCSIFADDR, &r))
			printf("address: %m\n");
		r.ifr_flags = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
		if (ioctl(s, SIOCSIFFLAGS, &r))
			printf("up: %m\n");
		setsockopt(s, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
		struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(9), .sin_addr.s_addr = inet_addr("10.255.255.255")};
		static char b[1400];
		int sent = 0;
		// the cable goes in the middle of it: a child goes on sending
		int kid = fork();
		if (!kid)
			for (;;)
				sendto(s, b, sizeof(b), MSG_DONTWAIT, (void *)&to, sizeof(to)), usleep(200);
		for (int k = 0; k < 400; k++, usleep(100))
			sent += sendto(s, b, sizeof(b), MSG_DONTWAIT, (void *)&to, sizeof(to)) > 0;
		if (!i || i == 29)
			printf("plugged in, %d packets sent; unplugged\n", sent);
		put(G "/UDC", "\n");
		usleep(100000);
		kill(kid, 9);
		close(50), close(s);
	}
	printf("UNPLUGGED 30 TIMES, STILL HERE\n");
	done();
}
