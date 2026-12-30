// q1overlay.h: what q1desktop and q1apps share to show X pixels as SteamVR dashboard overlays: images refreshed from CPU pixels (q1gfx.h),
// and the overlay's mouse, scroll and keyboard events turned into XTest input.
#pragma once
#include "q1gfx.h"

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include "phys_input.h"
#include "pointer_still.h"

// --- Xvfb framebuffer (XWD file) -----------------------------------------------------------------------------

struct Xwd {
	const uint8_t *pixels = nullptr;
	uint32_t width = 0, height = 0, stride = 0;
	bool bgr = true; // memory order B,G,R,X (red mask 0xff0000 on a little-endian server)
};

static inline uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline Xwd xwd_open(const char *path)
{
	Xwd x;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0)
		die("cannot open the Xvfb framebuffer file");
	const uint8_t *m = (const uint8_t *)mmap(nullptr, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED)
		die("mmap of the framebuffer failed");
	// XWDFileHeader: 25 big-endian CARD32 fields, then ncolors XWDColor (12 bytes), then the pixels
	uint32_t header_size = be32(m), bpp = be32(m + 44), red_mask = be32(m + 56), ncolors = be32(m + 76);
	x.width = be32(m + 16);
	x.height = be32(m + 20);
	x.stride = be32(m + 48);
	x.pixels = m + header_size + ncolors * 12;
	x.bgr = red_mask == 0xff0000;
	if (bpp != 32 || header_size + ncolors * 12 + (uint64_t)x.stride * x.height > (uint64_t)st.st_size)
		die("unsupported XWD framebuffer (32 bpp expected)");
	return x;
}

// --- X input (XTest) ---------------------------------------------------------------------------------------

struct XInput {
	Display *dpy = nullptr;
	KeyCode scratch = 0; // a keycode without keysyms, remapped for characters the keymap lacks
	PointerStill still;       // the moves that go out (pointer_still.h)
	int laser_x = 0, laser_y = 0; // the laser now
	PhysInput phys;          // real mice and keyboards
	std::function<bool(KeySym)> type; // a character typed without X keys (q1desktop: kwin_keys.h); false: not typed
};

static void x_find_scratch(XInput &xi)
{
	int lo, hi, per;
	XDisplayKeycodes(xi.dpy, &lo, &hi);
	KeySym *map = XGetKeyboardMapping(xi.dpy, lo, hi - lo + 1, &per);
	if (!map)
		return;
	for (int k = hi; k >= lo; k--) {
		bool empty = true;
		for (int i = 0; i < per; i++)
			if (map[(k - lo) * per + i] != NoSymbol)
				empty = false;
		if (empty) {
			xi.scratch = k;
			break;
		}
	}
	XFree(map);
}

static void x_key(XInput &xi, KeySym ks)
{
	Display *d = xi.dpy;
	KeyCode kc = XKeysymToKeycode(d, ks);
	bool shift = false;
	if (kc) {
		if (XkbKeycodeToKeysym(d, kc, 0, 0) != ks && XkbKeycodeToKeysym(d, kc, 0, 1) == ks)
			shift = true;
	} else if (xi.scratch) {
		KeySym syms[2] = {ks, ks};
		XChangeKeyboardMapping(d, xi.scratch, 2, syms, 1);
		XSync(d, False);
		kc = xi.scratch;
	} else {
		return;
	}
	KeyCode sh = XKeysymToKeycode(d, XK_Shift_L);
	if (shift && sh)
		XTestFakeKeyEvent(d, sh, True, 0);
	XTestFakeKeyEvent(d, kc, True, 0);
	XTestFakeKeyEvent(d, kc, False, 0);
	if (shift && sh)
		XTestFakeKeyEvent(d, sh, False, 0);
	XFlush(d);
}

// SteamVR keyboard input: UTF-8 text, with \b (backspace), \n (enter) and \t
static void x_type(XInput &xi, const char *s, size_t n)
{
	for (size_t i = 0; i < n && s[i];) {
		uint32_t c = (uint8_t)s[i], len = 1;
		if (c >= 0xf0 && i + 3 < n) {
			c = (c & 7) << 18 | (s[i + 1] & 0x3f) << 12 | (s[i + 2] & 0x3f) << 6 | (s[i + 3] & 0x3f);
			len = 4;
		} else if (c >= 0xe0 && i + 2 < n) {
			c = (c & 15) << 12 | (s[i + 1] & 0x3f) << 6 | (s[i + 2] & 0x3f);
			len = 3;
		} else if (c >= 0xc0 && i + 1 < n) {
			c = (c & 31) << 6 | (s[i + 1] & 0x3f);
			len = 2;
		}
		i += len;
		KeySym ks;
		switch (c) {
		case '\b': ks = XK_BackSpace; break;
		case '\n': case '\r': ks = XK_Return; break;
		case '\t': ks = XK_Tab; break;
		case 0x1b: ks = XK_Escape; break;
		case 0x7f: ks = XK_Delete; break;
		default: ks = c < 0x100 ? c : 0x01000000 | c; break;
		}
		if (!xi.type || !xi.type(ks))
			x_key(xi, ks);
	}
}

static void x_button(XInput &xi, unsigned b, bool down)
{
	XTestFakeButtonEvent(xi.dpy, b, down, 0);
	XFlush(xi.dpy);
}

// An overlay mouse or keyboard event as X input on a width x height screen; false if it is not an input event.
static bool x_input_event(XInput &xi, const VREvent_t &ev, uint32_t width, uint32_t height)
{
	switch (ev.eventType) {
	case VREvent_MouseMove: {
		// overlay mouse coordinates have their origin at the bottom left
		int mx = (int)ev.data.mouse.x, my = (int)height - 1 - (int)ev.data.mouse.y;
		mx = std::max(0, std::min((int)width - 1, mx));
		my = std::max(0, std::min((int)height - 1, my));
		xi.laser_x = mx, xi.laser_y = my;
		if (!xi.phys.pointer.laser_move())
			return true;
		if (xi.still.move(mx, my)) {
			XTestFakeMotionEvent(xi.dpy, -1, mx, my, 0);
			XFlush(xi.dpy);
		}
		return true;
	}
	case VREvent_MouseButtonDown:
	case VREvent_MouseButtonUp: {
		unsigned b = ev.data.mouse.button == VRMouseButton_Right ? 3
			   : ev.data.mouse.button == VRMouseButton_Middle ? 2 : 1;
		xi.phys.take();
		bool click = xi.phys.pointer.laser_button(b, ev.eventType == VREvent_MouseButtonDown);
		if (xi.still.move(xi.laser_x, xi.laser_y, true)) // the click lands where the laser is
			XTestFakeMotionEvent(xi.dpy, -1, xi.laser_x, xi.laser_y, 0);
		if (!click) { // it only took the pointer back from the mouse
			XFlush(xi.dpy);
			return true;
		}
		xi.still.button(b, ev.eventType == VREvent_MouseButtonDown);
		x_button(xi, b, ev.eventType == VREvent_MouseButtonDown);
		return true;
	}
	case VREvent_ScrollDiscrete: {
		// X wheel buttons: 4 up, 5 down, 6 left, 7 right
		int n = (int)ev.data.scroll.ydelta;
		for (int i = 0; i < abs(n); i++) {
			x_button(xi, n > 0 ? 4 : 5, true);
			x_button(xi, n > 0 ? 4 : 5, false);
		}
		n = (int)ev.data.scroll.xdelta;
		for (int i = 0; i < abs(n); i++) {
			x_button(xi, n > 0 ? 7 : 6, true);
			x_button(xi, n > 0 ? 7 : 6, false);
		}
		return true;
	}
	case VREvent_FocusEnter:
		xi.phys.take();
		xi.phys.pointer.laser_enter();
		return true;
	case VREvent_KeyboardCharInput:
		x_type(xi, ev.data.keyboard.cNewInput, sizeof(ev.data.keyboard.cNewInput));
		return true;
	default:
		return false;
	}
}

// The options gamescope gives an app's overlay: physical width, mouse input, scroll, control bar with keyboard
// and close, click stabilization.
static void overlay_setup(VROverlayHandle_t ov, float width_m, uint32_t width, uint32_t height)
{
	VROverlay()->SetOverlayWidthInMeters(ov, width_m);
	VROverlay()->SetOverlayInputMethod(ov, VROverlayInputMethod_Mouse);
	HmdVector2_t scale = {(float)width, (float)height};
	VROverlay()->SetOverlayMouseScale(ov, &scale);
	VROverlay()->SetOverlayFlag(ov, VROverlayFlags_SendVRDiscreteScrollEvents, true);
	VROverlay()->SetOverlayFlag(ov, VROverlayFlags_EnableControlBar, true);
	VROverlay()->SetOverlayFlag(ov, VROverlayFlags_EnableControlBarKeyboard, true);
	VROverlay()->SetOverlayFlag(ov, VROverlayFlags_EnableControlBarClose, true);
	VROverlay()->SetOverlayFlag(ov, VROverlayFlags_EnableClickStabilization, true);
}
