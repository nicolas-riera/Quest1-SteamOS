// xkey: types one key combination into the focused window of an X display, with XTest (for q1apps tests without a
// person, issue #83: e.g. Shift+Escape opens Chromium's task manager).
// Build (headset): gcc -O2 -o xkey xkey.c -lX11 -lXtst. Run: DISPLAY=:1 ./xkey Shift_L Escape
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <stdio.h>

int main(int argc, char **argv)
{
	Display *d = XOpenDisplay(NULL);
	if (!d || argc < 2) {
		fprintf(stderr, "usage: xkey <keysym>... (pressed in order, released in reverse)\n");
		return 1;
	}
	for (int i = 1; i < argc; i++) {
		KeySym k = XStringToKeysym(argv[i]);
		if (k == NoSymbol) {
			fprintf(stderr, "xkey: unknown keysym %s\n", argv[i]);
			return 1;
		}
		XTestFakeKeyEvent(d, XKeysymToKeycode(d, k), True, CurrentTime);
	}
	for (int i = argc - 1; i >= 1; i--)
		XTestFakeKeyEvent(d, XKeysymToKeycode(d, XStringToKeysym(argv[i])), False, CurrentTime);
	XFlush(d);
	XCloseDisplay(d);
	return 0;
}
