// mangoapp.h: the Steam Frame's own performance overlay, for q1-perfhud to show (2026-12-29; docs/frame-features.md, "Performance overlay")
//
// On the Frame Steam's setting drives mangoapp, a client of gamescope. gamescope does not run here, but mangoapp needs little of it: a message for each
// frame, and somebody who puts its window over the game. So it runs on a display of its own (Xvfb), told of SteamVR's frames, and its window is the overlay's
// texture. The program and the libraries it was made with are the Frame's, fetched by the installer (sources.json, frame_hud), never in this repository.
//
// It reads the chip as an AMD one: MangoHud knows this chip's driver, but leaves its temperature out (it wants an underscore in the file's name). The unit
// shows this program and it a /sys/class and a PCI bus with those files (q1-mangoapp-sys, device/holo-frame-perf.sh), and they are written here.
#pragma once

#include "mango_msg.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/prctl.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

#define MANGO_DIR "/usr/lib/quest1/mangoapp"
#define MANGO_SYS "/run/q1-mangoapp"

class MangoApp
{
public:
	static bool There() { return !access(MANGO_DIR "/mangoapp", X_OK) && !access(MANGO_SYS "/gpu/gpu_busy_percent", W_OK); }

	//! False: it did not come up (said once)
	bool Start(const std::string &steamsConf, int level)
	{
		Level(level);
		// the queue that mangoapp opens has the key of a file that is not there, on the Frame too: any older messages in it go
		queue = msgget((key_t)-1, 0666 | IPC_CREAT);
		if (queue >= 0)
			msgctl(queue, IPC_RMID, nullptr);
		queue = msgget((key_t)-1, 0600 | IPC_CREAT);
		Conf(steamsConf);
		int num[2];
		if (queue < 0 || pipe2(num, O_CLOEXEC))
			return Failed("no message queue");
		char fd[16], screen[32], w[16] = "";
		snprintf(fd, sizeof(fd), "%d", num[1]);
		snprintf(screen, sizeof(screen), "%ux%ux24", MangoSize(2).w, MangoSize(4).h); // (as large as any level's)
		const char *x[] = {"Xvfb", "-displayfd", fd, "-screen", "0", screen, "-nolisten", "tcp", "-noreset", nullptr};
		server = Run(x, num[1], nullptr);
		close(num[1]);
		const ssize_t got = read(num[0], w, sizeof(w) - 1); // (it says its number once it is up)
		close(num[0]);
		if (got <= 0)
			return Failed("no display for it");
		const std::string display = ":" + std::to_string(atoi(w));
		for (int i = 0; i < 20 && !(dpy = XOpenDisplay(display.c_str())); i++)
			usleep(100000);
		if (!dpy)
			return Failed("its display does not answer");
		XSetErrorHandler([](Display *, XErrorEvent *) { return 0; }); // (a window that went away between two calls)
		const char *m[] = {MANGO_DIR "/lib/ld-linux-aarch64.so.1", "--library-path", MANGO_DIR "/lib:/usr/lib", MANGO_DIR "/mangoapp", nullptr};
		app = Run(m, -1, display.c_str());
		return app > 0 || Failed("it does not start");
	}

	//! The panels' rate, as gamescope says it
	void Rate(uint32_t hz)
	{
		const long v = hz;
		XChangeProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "GAMESCOPE_DISPLAY_REFRESH_RATE_FEEDBACK", False), 6 /* CARDINAL */, 32, PropModeReplace,
		                (const unsigned char *)&v, 1);
		XFlush(dpy);
	}

	//! This level's window from now on
	void Level(int level)
	{
		size = MangoSize(level);
		window = 0;
		if (img) {
			XShmDetach(dpy, &shm);
			img->data = nullptr; // (not malloc's: XDestroyImage would free it)
			XDestroyImage(img);
			shmdt(shm.shmaddr);
			img = nullptr;
		}
	}

	void Stop()
	{
		if (dpy)
			XCloseDisplay(dpy);
		for (pid_t p : {app, server})
			if (p > 0)
				kill(p, SIGKILL);
		if (queue >= 0)
			msgctl(queue, IPC_RMID, nullptr);
		dpy = nullptr, app = server = 0, queue = -1;
	}

	bool Runs() const { return app > 0 && server > 0 && !kill(app, 0) && !kill(server, 0); }

	//! Steam wrote its file: mangoapp looks at its own, and reads it again
	void Conf(const std::string &steams)
	{
		if (FILE *f = fopen(MANGO_SYS "/mangohud.conf", "w")) {
			fputs(MangoConf(steams).c_str(), f);
			fclose(f);
		}
	}

	static void Tell(const char *file, long long v)
	{
		char path[96], text[32];
		snprintf(path, sizeof(path), MANGO_SYS "/%s", file);
		const int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC), n = snprintf(text, sizeof(text), "%lld\n", v);
		if (fd >= 0) {
			if (write(fd, text, (size_t)n) != n)
				perror("perfhud: mangoapp's files");
			close(fd);
		}
	}
	static void Tell(const char *file, const std::string &v)
	{
		if (FILE *f = fopen((std::string(MANGO_SYS "/") + file).c_str(), "w")) {
			fprintf(f, "%s\n", v.c_str());
			fclose(f);
		}
	}

	//! The frames since the last time. All at once: it draws once for them
	void Frames(const std::vector<uint64_t> &ns, uint32_t pid, uint32_t hz)
	{
		for (uint64_t t : ns) {
			const MangoMsg m = MangoFrame(pid, t, size.w, size.h, hz);
			if (msgsnd(queue, &m, sizeof(m) - sizeof(m.type), IPC_NOWAIT))
				break; // (full: it is not up yet, or it is late)
		}
	}

	//! Its window as it is now, BGRA with the colours times their alpha. Null: none yet
	const uint8_t *Picture(int &w, int &h, int &stride)
	{
		if (!window && !Find())
			return nullptr;
		if (!XShmGetImage(dpy, window, img, 0, 0, AllPlanes))
			return nullptr;
		w = img->width, h = img->height, stride = img->bytes_per_line;
		return (const uint8_t *)img->data;
	}

private:
	static bool Failed(const char *what)
	{
		fprintf(stderr, "perfhud: the Frame's overlay: %s\n", what);
		return false;
	}

	//! A child that ends with this program. `keep`: a descriptor for it
	static pid_t Run(const char **argv, int keep, const char *display)
	{
		const pid_t p = fork();
		if (p)
			return p;
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		if (getppid() == 1)
			_exit(1);
		signal(SIGCHLD, SIG_DFL);
		if (keep >= 0)
			fcntl(keep, F_SETFD, 0);
		// (neither is a client of the graphics driver: Mesa draws on the CPU, on one thread)
		unsetenv("LD_PRELOAD");
		unsetenv("LD_LIBRARY_PATH");
		if (display) {
			setenv("DISPLAY", display, 1);
			setenv("MANGOHUD_CONFIGFILE", MANGO_SYS "/mangohud.conf", 1);
			setenv("LP_NUM_THREADS", "1", 1);
			setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
		}
		if (!getenv("PERFHUD_DEBUG"))
			if (const int null = open("/dev/null", O_RDWR); null >= 0)
				dup2(null, 1), dup2(null, 2);
		if (nice(5) == -1 && errno)
			perror("perfhud: nice");
		execvp(argv[0], (char **)argv);
		_exit(127);
	}

	bool Find()
	{
		Window root, parent, *all = nullptr;
		unsigned n = 0;
		if (!XQueryTree(dpy, DefaultRootWindow(dpy), &root, &parent, &all, &n))
			return false;
		XWindowAttributes a = {};
		Window w = 0;
		for (unsigned i = 0; i < n && !w; i++)
			if (XGetWindowAttributes(dpy, all[i], &a) && a.map_state == IsViewable && a.width > 1)
				w = all[i];
		if (all)
			XFree(all);
		if (!w)
			return false;
		if (a.width != (int)size.w || a.height != (int)size.h) { // it asks for the messages' size itself for level 2's bar only
			XResizeWindow(dpy, w, size.w, size.h);
			XSync(dpy, False);
			return false;
		}
		if (!img) {
			img = XShmCreateImage(dpy, a.visual, (unsigned)a.depth, ZPixmap, nullptr, &shm, size.w, size.h);
			if (!img)
				return false;
			img->data = nullptr;
			shm.shmid = shmget(IPC_PRIVATE, (size_t)img->bytes_per_line * size.h, IPC_CREAT | 0600);
			shm.shmaddr = shm.shmid >= 0 ? (char *)shmat(shm.shmid, nullptr, 0) : (char *)-1;
			shm.readOnly = False;
			if (shm.shmaddr == (char *)-1 || !XShmAttach(dpy, &shm)) {
				XDestroyImage(img);
				img = nullptr;
				return false;
			}
			img->data = shm.shmaddr;
			XSync(dpy, False);
			shmctl(shm.shmid, IPC_RMID, nullptr); // (gone with the two that use it)
		}
		window = w;
		return true;
	}

	MangoWindow size = {};
	int queue = -1;
	pid_t server = 0, app = 0;
	Display *dpy = nullptr;
	Window window = 0;
	XImage *img = nullptr;
	XShmSegmentInfo shm = {};
};
