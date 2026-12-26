// What SteamVR's keyboard types, given to the desktop's kwin as characters (its fake input protocol, keyboard_keysym).
// The nested kwin reads the X keys of its window with a layout of its own (KDE's settings, ~/.config/kxkbrc), and that X
// display is always a US one: with KDE in French, the key that makes an "a" there came out as a "q" (2026-12-26, #199),
// so the user's "fastfetch" was "fqstfetch". kwin finds the key of a character itself, Shift and AltGr with it, and
// device/quest1-xkb.py gives every layout spare keys for the characters that it lacks. Before kwin is up, or without this
// interface, q1desktop goes on with X keys.
// kwin gives the interface to the program that a desktop entry names: quest1-desktop-input.desktop (device/holo-desktop.sh).
#pragma once

#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include <initializer_list>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

// The interface as plasma-wayland-protocols' fake-input.xml describes it, version 6: the requests in their order (their
// place is their number), the ones used here with their arguments.
static const wl_message kwin_fake_input_requests[] = {
	{"authenticate", "ss", nullptr}, {"pointer_motion", "ff", nullptr}, {"button", "uu", nullptr},
	{"axis", "uf", nullptr}, {"touch_down", "2uff", nullptr}, {"touch_motion", "2uff", nullptr},
	{"touch_up", "2u", nullptr}, {"touch_cancel", "2", nullptr}, {"touch_frame", "2", nullptr},
	{"pointer_motion_absolute", "3ff", nullptr}, {"keyboard_key", "4uu", nullptr}, {"destroy", "5", nullptr},
	{"keyboard_keysym", "6uu", nullptr},
};
static const wl_interface kwin_fake_input_interface = {"org_kde_kwin_fake_input", 6, 13, kwin_fake_input_requests, 0, nullptr};
enum { KWIN_FAKE_INPUT_AUTHENTICATE = 0, KWIN_FAKE_INPUT_KEYBOARD_KEYSYM = 12 };

class KwinKeys
{
public:
	// The desktop's Wayland socket (a path), null: never used
	explicit KwinKeys(const char *socket) : m_socket(socket) {}
	~KwinKeys() { close(); }

	// Press and release of a character; false: kwin can't be asked, the caller types it another way. A character that has a
	// keysym of its own (Cyrillic, Greek, kana...) goes under it: layouts name their keys so, and kwin compares the names.
	bool type(uint32_t keysym)
	{
		if (!ready())
			return false;
		if (keysym >= 0x01000100)
			keysym = xkb_utf32_to_keysym(keysym - 0x01000000);
		for (uint32_t state : {1u, 0u})
			wl_proxy_marshal(m_input, KWIN_FAKE_INPUT_KEYBOARD_KEYSYM, keysym, state);
		if (wl_display_flush(m_display) < 0) {
			close();
			return false;
		}
		return true;
	}

private:
	static void global(void *self, wl_registry *r, uint32_t name, const char *interface, uint32_t version)
	{
		auto *k = (KwinKeys *)self;
		if (!k->m_input && version >= 6 && !strcmp(interface, kwin_fake_input_interface.name))
			k->m_input = (wl_proxy *)wl_registry_bind(r, name, &kwin_fake_input_interface, 6);
	}
	static void global_remove(void *, wl_registry *, uint32_t) {}
	static void done(void *flag, wl_callback *, uint32_t) { *(bool *)flag = true; }

	// What kwin sent (outputs that come and go), read without waiting longer than ms; false: the connection is over.
	bool read(int ms)
	{
		while (wl_display_prepare_read(m_display) != 0)
			if (wl_display_dispatch_pending(m_display) < 0)
				return false;
		wl_display_flush(m_display);
		pollfd p = {wl_display_get_fd(m_display), POLLIN, 0};
		if (poll(&p, 1, ms) <= 0)
			wl_display_cancel_read(m_display);
		else if (wl_display_read_events(m_display) < 0)
			return false;
		return wl_display_dispatch_pending(m_display) >= 0;
	}

	bool ready()
	{
		if (m_display) {
			if (read(0))
				return m_input != nullptr;
			close();
		}
		timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		if (!m_socket || t.tv_sec < m_next_try || !(m_display = wl_display_connect(m_socket)))
			return false;
		m_next_try = t.tv_sec + 5; // a kwin that does not answer, or refuses: not asked at each character
		static const wl_registry_listener rl = {global, global_remove};
		static const wl_callback_listener cl = {done};
		bool answered = false;
		wl_registry *reg = wl_display_get_registry(m_display);
		wl_registry_add_listener(reg, &rl, this);
		wl_callback *cb = wl_display_sync(m_display);
		wl_callback_add_listener(cb, &cl, &answered);
		bool alive = true;
		for (int i = 0; i < 10 && alive && !answered; i++)
			alive = read(50);
		wl_callback_destroy(cb);
		if (!alive || !answered || !m_input) {
			wl_registry_destroy(reg);
			close();
			return false;
		}
		m_registry = reg;
		wl_proxy_marshal(m_input, KWIN_FAKE_INPUT_AUTHENTICATE, "SteamVR's keyboard", "types what the headset's keyboard sends");
		return true;
	}

	void close()
	{
		if (m_input)
			wl_proxy_destroy(m_input);
		if (m_registry)
			wl_registry_destroy(m_registry);
		if (m_display)
			wl_display_disconnect(m_display);
		m_input = nullptr, m_registry = nullptr, m_display = nullptr;
	}

	const char *m_socket;
	wl_display *m_display = nullptr;
	wl_registry *m_registry = nullptr;
	wl_proxy *m_input = nullptr;
	time_t m_next_try = 0;
};
