// xwins: test windows for q1apps (src/q1desktop/q1apps.cpp, issue #83), on Steam's X display.
// One X client maps, 2 s apart: main window A, main window B, a dialog for A (WM_TRANSIENT_FOR), and a menu
// (override-redirect). Then it unmaps B, waits, and exits. Every window answers WM_DELETE_WINDOW by unmapping itself,
// so closing an overlay can be watched too. Each step is printed; q1apps' log should show one overlay for A and one
// for B, the dialog and the menu in A's group, and B's overlay going when B goes.
// Build (headset): gcc -O2 -o xwins xwins.c -lX11. Run: DISPLAY=:1 ./xwins [seconds to stay at the end, 8]
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static Display *d;
static Atom wm_delete, wm_protocols;

static Window make(const char *name, unsigned long color, int w, int h, int override)
{
	XSetWindowAttributes a = {0};
	a.background_pixel = color;
	a.override_redirect = override;
	Window win = XCreateWindow(d, DefaultRootWindow(d), 100, 100, w, h, 0, CopyFromParent, InputOutput, CopyFromParent,
	                           CWBackPixel | CWOverrideRedirect, &a);
	XStoreName(d, win, name);
	XChangeProperty(d, win, XInternAtom(d, "_NET_WM_NAME", False), XInternAtom(d, "UTF8_STRING", False), 8,
	                PropModeReplace, (const unsigned char *)name, strlen(name));
	XSetWMProtocols(d, win, &wm_delete, 1);
	return win;
}

static void pump(double secs)
{
	struct timespec t0, t;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	do {
		while (XPending(d)) {
			XEvent e;
			XNextEvent(d, &e);
			if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == wm_delete) {
				char *n = NULL;
				XFetchName(d, e.xclient.window, &n);
				printf("xwins: WM_DELETE_WINDOW for \"%s\": unmapped\n", n ? n : "?");
				fflush(stdout);
				if (n)
					XFree(n);
				XUnmapWindow(d, e.xclient.window);
			}
		}
		XFlush(d);
		usleep(20000);
		clock_gettime(CLOCK_MONOTONIC, &t);
	} while ((t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9 < secs);
}

static void step(const char *what)
{
	printf("xwins: %s\n", what);
	fflush(stdout);
}

int main(int argc, char **argv)
{
	double stay = argc > 1 ? atof(argv[1]) : 8;
	d = XOpenDisplay(NULL);
	if (!d) {
		fprintf(stderr, "xwins: no display\n");
		return 1;
	}
	wm_delete = XInternAtom(d, "WM_DELETE_WINDOW", False);
	wm_protocols = XInternAtom(d, "WM_PROTOCOLS", False);
	Window a = make("xwins main A", 0x8040c0, 1280, 720, 0);
	Window b = make("xwins main B", 0x40c080, 1280, 720, 0);
	Window dlg = make("xwins dialog for A", 0xc0c040, 400, 300, 0);
	XSetTransientForHint(d, dlg, a);
	Window menu = make("xwins menu", 0xc04040, 200, 150, 1);
	step("map main A"), XMapWindow(d, a), pump(2);
	step("map main B"), XMapWindow(d, b), pump(2);
	step("map dialog for A"), XMapWindow(d, dlg), pump(2);
	step("map menu"), XMapWindow(d, menu), pump(2);
	step("unmap menu"), XUnmapWindow(d, menu), pump(1);
	step("unmap main B"), XUnmapWindow(d, b), pump(stay);
	step("exit");
	XCloseDisplay(d);
	return 0;
}
