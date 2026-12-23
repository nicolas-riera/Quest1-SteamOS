// phys_input.h: real mice and keyboards (Bluetooth, USB) for the desktop and the apps shown as SteamVR overlays.
//
// 2026-12-23: a Bluetooth mouse connected and did nothing, in the desktop mode either: only the laser and SteamVR's keyboard were
// turned into X input. On the Steam Frame gamescope reads the seat's devices with libinput and gives them to the window the laser
// was on last, SteamVR drawing the cursor where gamescope says (its --vr-session-manager mode, src/LibInputHandler.cpp). The same here.
//
// q1desktop and q1apps both listen; the one whose overlay the laser was on last, or that was shown last, owns the devices (a file in
// XDG_RUNTIME_DIR holds its pid), and gives them up when nothing of it is visible.
#pragma once
#include "phys_pointer.h"

#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <fcntl.h>
#include <libinput.h>
#include <libudev.h>
#include <linux/input-event-codes.h>
#include <openvr.h>
#include <signal.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

class PhysInput {
public:
	~PhysInput()
	{
		if (li)
			libinput_unref(li);
		if (ud)
			udev_unref(ud);
	}

	//! Opens the seat's devices; what comes and goes later is followed. False: no devices, the laser alone.
	bool open_seat()
	{
		static const libinput_interface io = {
			[](const char *path, int flags, void *) {
				int fd = open(path, flags | O_CLOEXEC);
				return fd < 0 ? -errno : fd;
			},
			[](int fd, void *) { close(fd); },
		};
		ud = udev_new();
		li = ud ? libinput_udev_create_context(&io, nullptr, ud) : nullptr;
		if (!li || libinput_udev_assign_seat(li, "seat0") != 0) {
			fprintf(stderr, "no libinput: mice and keyboards are not followed\n");
			if (li)
				li = libinput_unref(li);
			return false;
		}
		const char *run = getenv("XDG_RUNTIME_DIR");
		owner_path = std::string(run ? run : "/tmp") + "/q1-mouse-owner";
		return true;
	}

	int fd() const { return li ? libinput_get_fd(li) : -1; }

	//! The laser is on this program's overlay, or it was just shown: the devices are its own from now on.
	void take()
	{
		if (li && owner() != getpid())
			write_owner(getpid());
	}

	//! Reads what came. dpy: the X display; w x h: its screen; (lx, ly): the laser's place; ov: the overlay that gets it, if
	//! visible. Returns whether anything went to it.
	bool dispatch(Display *dpy, int w, int h, int lx, int ly, vr::VROverlayHandle_t ov, bool visible)
	{
		if (!li)
			return false;
		libinput_dispatch(li);
		pid_t who = owner();
		if (!visible && who == getpid()) {
			write_owner(0);
			who = 0;
		} else if (visible && who != getpid() && (who <= 0 || (kill(who, 0) != 0 && errno == ESRCH))) {
			write_owner(getpid());
			who = getpid();
		}
		bool mine = visible && who == getpid(), any = false, moved = false;
		if (!mine)
			release(dpy);
		while (libinput_event *e = libinput_get_event(li)) {
			libinput_device *d = libinput_event_get_device(e);
			auto type = libinput_event_get_type(e);
			if (type == LIBINPUT_EVENT_DEVICE_ADDED && !wanted(d))
				libinput_device_set_user_data(d, this); // (any mark: not one of ours)
			else if (mine && !libinput_device_get_user_data(d))
				any |= event(dpy, e, type, w, h, lx, ly, moved);
			libinput_event_destroy(e);
		}
		if (moved)
			XTestFakeMotionEvent(dpy, -1, (int)pointer.x, (int)pointer.y, 0);
		if (any)
			XFlush(dpy);
		cursor(ov, mine && pointer.on, h, moved);
		return any;
	}

	//! What is still held goes up (the overlay is no longer the one that gets the devices).
	void release(Display *dpy)
	{
		if (keys.empty() && buttons.empty())
			return;
		for (unsigned k : keys)
			XTestFakeKeyEvent(dpy, k, False, 0);
		for (unsigned b : buttons)
			XTestFakeButtonEvent(dpy, b, False, 0);
		keys.clear();
		buttons.clear();
		XFlush(dpy);
	}

	PhysPointer pointer;

private:
	//! Mice, touchpads and whole keyboards; not the headset's power and volume keys, nor its controllers.
	static bool wanted(libinput_device *d)
	{
		return libinput_device_has_capability(d, LIBINPUT_DEVICE_CAP_POINTER) ||
		       (libinput_device_has_capability(d, LIBINPUT_DEVICE_CAP_KEYBOARD) &&
		        libinput_device_keyboard_has_key(d, KEY_A) == 1 && libinput_device_keyboard_has_key(d, KEY_ENTER) == 1);
	}

	static unsigned x_button_of(uint32_t code)
	{
		switch (code) {
		case BTN_LEFT: return 1;
		case BTN_MIDDLE: return 2;
		case BTN_RIGHT: return 3;
		case BTN_SIDE: case BTN_BACK: return 8;
		case BTN_EXTRA: case BTN_FORWARD: return 9;
		default: return 0;
		}
	}

	bool event(Display *dpy, libinput_event *e, libinput_event_type type, int w, int h, int lx, int ly, bool &moved)
	{
		switch (type) {
		case LIBINPUT_EVENT_POINTER_MOTION: {
			auto *p = libinput_event_get_pointer_event(e);
			pointer.move(libinput_event_pointer_get_dx(p), libinput_event_pointer_get_dy(p), w, h, lx, ly);
			return moved = true;
		}
		case LIBINPUT_EVENT_POINTER_BUTTON: {
			auto *p = libinput_event_get_pointer_event(e);
			unsigned b = x_button_of(libinput_event_pointer_get_button(p));
			bool down = libinput_event_pointer_get_button_state(p) == LIBINPUT_BUTTON_STATE_PRESSED;
			if (!b || (!down && !buttons.count(b)))
				return false;
			pointer.move(0, 0, w, h, lx, ly); // the click lands where the pointer is
			XTestFakeMotionEvent(dpy, -1, (int)pointer.x, (int)pointer.y, 0);
			XTestFakeButtonEvent(dpy, b, down, 0);
			if (down)
				buttons.insert(b);
			else
				buttons.erase(b);
			return true;
		}
		case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL: {
			auto *p = libinput_event_get_pointer_event(e);
			bool any = false;
			for (int i = 0; i < 2; i++) {
				auto axis = i ? LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL : LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL;
				if (!libinput_event_pointer_has_axis(p, axis))
					continue;
				int n = wheel[i].add(libinput_event_pointer_get_scroll_value_v120(p, axis));
				unsigned b = i ? (n > 0 ? 7 : 6) : (n > 0 ? 5 : 4); // X's wheel: 4 up, 5 down, 6 left, 7 right
				for (int k = 0; k < abs(n); k++) {
					XTestFakeButtonEvent(dpy, b, True, 0);
					XTestFakeButtonEvent(dpy, b, False, 0);
					any = true;
				}
			}
			return any;
		}
		case LIBINPUT_EVENT_KEYBOARD_KEY: {
			auto *k = libinput_event_get_keyboard_event(e);
			unsigned code = libinput_event_keyboard_get_key(k) + 8; // X's keycodes
			bool down = libinput_event_keyboard_get_key_state(k) == LIBINPUT_KEY_STATE_PRESSED;
			if (code > 255 || (!down && !keys.count(code)))
				return false;
			XTestFakeKeyEvent(dpy, code, down, 0);
			if (down)
				keys.insert(code);
			else
				keys.erase(code);
			return true;
		}
		default:
			return false;
		}
	}

	//! SteamVR draws its cursor on the overlay at the mouse's place, instead of the laser's.
	void cursor(vr::VROverlayHandle_t ov, bool on, int h, bool moved)
	{
		if (shown != vr::k_ulOverlayHandleInvalid && (!on || shown != ov)) {
			vr::VROverlay()->ClearOverlayCursorPositionOverride(shown);
			shown = vr::k_ulOverlayHandleInvalid;
		}
		if (on && (moved || shown != ov)) {
			vr::HmdVector2_t at = {(float)pointer.x, (float)(h - pointer.y)};
			vr::VROverlay()->SetOverlayCursorPositionOverride(ov, &at);
			shown = ov;
		}
	}

	pid_t owner() const
	{
		char b[16] = {0};
		int f = open(owner_path.c_str(), O_RDONLY | O_CLOEXEC);
		if (f < 0)
			return 0;
		ssize_t n = read(f, b, sizeof(b) - 1);
		close(f);
		return n > 0 ? atoi(b) : 0;
	}

	void write_owner(pid_t p)
	{
		std::string tmp = owner_path + "." + std::to_string(getpid());
		if (FILE *f = fopen(tmp.c_str(), "w")) {
			fprintf(f, "%d\n", (int)p);
			fclose(f);
			rename(tmp.c_str(), owner_path.c_str());
		}
	}

	udev *ud = nullptr;
	libinput *li = nullptr;
	std::string owner_path;
	std::set<unsigned> keys, buttons;
	WheelNotches wheel[2];
	vr::VROverlayHandle_t shown = vr::k_ulOverlayHandleInvalid;
};
