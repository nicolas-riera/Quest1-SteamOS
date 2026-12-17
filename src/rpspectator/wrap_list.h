// wrap_list.h: one wrapper per interface vrclient hands out, with no limit on how many.
//
// Steam asks vrclient for IVROverlayView_003 at each spectator session. After a SteamVR restart the object it gets is
// sometimes at a new address (3 new ones in 10 restarts, 2026-12-17), so a long-running Steam collects them. Until
// 2026-12-17 the proxies were in an array of 8: the 9th interface went out unwrapped, and Steam's next spectator
// session called vrclient's OpenGL view, which calls the missing glCreateMemoryObjectsEXT: Steam died with SIGSEGV
// at address 0 (dump of 2026-12-16 20:53, the proxy's counter at 8, the crash in IVROverlayView::AcquireOverlayView
// with no frame of ours on the stack). Entries are never freed: Steam may still hold any wrapper it was given, and
// each is a few bytes.
//
// Standard C only, so that test_wrap_list.c runs off the headset. The caller holds its own lock around these calls.
#ifndef QUEST1_WRAP_LIST_H
#define QUEST1_WRAP_LIST_H

#include <stddef.h>

struct wrap_entry {
	const void *real;
	void *wrapper;
	struct wrap_entry *next;
};

//! The wrapper to hand out for real: its existing one, real itself when it is already one of ours (a library
//! between the caller and vrclient asks through here too, and a wrapper wrapped again would call itself), or a new
//! one from make(real, arg), entry allocated with alloc. NULL only when make or alloc fails.
static void *wrap_list_get(struct wrap_entry **head, const void *real, void *(*make)(const void *real, void *arg),
                           void *arg, void *(*alloc)(size_t))
{
	if (!real)
		return NULL;
	for (struct wrap_entry *e = *head; e; e = e->next) {
		if (e->wrapper == real)
			return (void *)real;
		if (e->real == real)
			return e->wrapper;
	}
	struct wrap_entry *e = (struct wrap_entry *)alloc(sizeof(*e));
	if (!e)
		return NULL;
	void *w = make(real, arg);
	if (!w)
		return NULL; // e is leaked: a few bytes, only when memory has run out
	e->real = real;
	e->wrapper = w;
	e->next = *head;
	*head = e;
	return w;
}

#endif
