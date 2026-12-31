// libquest1_texhold.so, preloaded into vrcompositor: what it deletes too early no longer crashes it (issues #12, #38,
// #39).
//
// vrcompositor 2.19.3 goes on using the textures and shared images of a dashboard overlay after it deleted them, when the
// client that owns the overlay destroys it while the dashboard shows it (docs/streaming.md, "The crash at a stream's
// end"; docs/desktop.md):
// - ReleaseTexture (vrcompositor+0x2deaa0) takes one reference off and clears the caller's pointer only when it was the
//   last one. The dashboard keeps an overlay's picture in two fields; the second one keeps its pointer after its
//   release, and the next use of that slot releases it again: a count in freed memory, freed once more or not.
// - the table of the resources shared with the clients keeps an entry whose resource is gone, and asks that resource for
//   its file descriptor (a virtual call, +0x11a140) when the client wants a semaphore for it.
// "free(): invalid pointer", "double free or corruption", a jump into garbage, a hang in the crash handler: seen as a
// stream ended, as Steam restarted, as an app closed, and on 2026-12-22 as a page of Steam's UI ended with the dashboard
// open.
//
// Valve's binary is not changed. operator delete is wrapped here: these objects, destroyed and all, are kept for a while
// before their memory is given back, in a state that makes the use too many harmless. A texture's count stays at 0: one
// more release takes it to -1, which is not 0, and returns. A resource's file descriptor is -1 and its name null: its
// dup() fails, and vrcompositor logs that it could not share a semaphore. HELD objects of 88 to 240 bytes are kept, the
// oldest is freed as one more comes.
//
// 3. ReleaseTexture takes no lock, and two threads were in it at once (release_turn.h): the clients' threads leave theirs to the render thread,
//    which does them before its own and at each picture it presents (quest1_texhold_turn, called by the Vulkan layer).
//
// They are recognised by the code around the call for the textures, by their class's RTTI name for the others
// (shared_objects.h): another build of vrcompositor without them gets the plain operator delete.
#define _GNU_SOURCE
#include <link.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/prctl.h>

#include "release_turn.h"
#include "shared_objects.h"

#define HELD 16384 // 4 MB at most

static _Atomic(void *) held[HELD];
static atomic_uint next_held;
static uintptr_t data_lo, data_hi, all_lo, all_hi; // the program's writable segment (its vtables), all of it; 0: not vrcompositor

static struct release_turn turn = {.lock = PTHREAD_MUTEX_INITIALIZER};
static atomic_int turn_state; // 0: the renderer not seen yet, 1: being taken, 2: taken

static bool render_thread(void)
{
	char name[16] = "";
	return prctl(PR_GET_NAME, name) == 0 && !strcmp(name, "RenderThread");
}

static void release_texture(void *renderer, void **texture)
{
	if (renderer == turn.renderer && !render_thread() && turn_wait(&turn, texture))
		return;
	if (renderer == turn.renderer && render_thread())
		turn_come(&turn);
	turn.release(renderer, texture);
}

//! On the render thread, between two pictures (src/vklayer-steamvr, vkQueuePresentKHR).
__attribute__((visibility("default"))) void quest1_texhold_turn(void)
{
	if (atomic_load(&turn_state) == 2 && render_thread())
		turn_come(&turn);
}

static int segments(struct dl_phdr_info *info, size_t size, void *arg)
{
	(void)size, (void)arg;
	for (int i = 0; i < info->dlpi_phnum; i++) { // the first object is the program itself
		const ElfW(Phdr) *p = &info->dlpi_phdr[i];
		if (p->p_type != PT_LOAD)
			continue;
		const uintptr_t lo = info->dlpi_addr + p->p_vaddr, hi = lo + p->p_memsz;
		all_lo = !all_lo || lo < all_lo ? lo : all_lo;
		all_hi = hi > all_hi ? hi : all_hi;
		if (p->p_flags & PF_W)
			data_lo = lo, data_hi = hi;
	}
	return 1;
}

__attribute__((constructor)) static void init(void)
{
	char name[32] = "";
	FILE *f = fopen("/proc/self/comm", "r");
	if (f) {
		if (!fgets(name, sizeof(name), f))
			name[0] = 0;
		fclose(f);
	}
	if (!strcmp(name, "vrcompositor\n"))
		dl_iterate_phdr(segments, NULL);
}

//! The RTTI name of the class p's vtable belongs to, NULL when it has none of the program's.
static const char *class_of(const void *p)
{
	uintptr_t vtable, type, name;
	memcpy(&vtable, p, sizeof(vtable));
	if ((vtable & 7) || vtable < data_lo + 8 || vtable >= data_hi)
		return NULL;
	type = ((const uintptr_t *)vtable)[-1];
	if ((type & 7) || type < data_lo || type >= data_hi - 16)
		return NULL;
	name = ((const uintptr_t *)type)[1];
	return name >= all_lo && name < all_hi ? (const char *)name : NULL;
}

static void delete_or_hold(void *p, enum kept kind)
{
	if (kind != KEPT_NO) {
		if (kind == KEPT_RESOURCE) {
			const int none = -1;
			const char *no_name = NULL;
			memcpy((char *)p + RESOURCE_FD, &none, sizeof(none));
			memcpy((char *)p + RESOURCE_NAME, &no_name, sizeof(no_name));
		}
		const unsigned n = atomic_fetch_add(&next_held, 1);
		if (n == 0)
			fprintf(stderr, "quest1_texhold: first object held\n");
		p = atomic_exchange(&held[n % HELD], p);
	}
	free(p);
}

static enum kept kind_of(const void *p, size_t size, const void *ra)
{
	if (size == TEXTURE_SIZE)
		return texture_release(ra, p, size) ? KEPT_TEXTURE : KEPT_NO;
	if (size < RESOURCE_NAME + sizeof(char *) - 16 || size > 256) // (a CSharedResourceData's block has 88 bytes)
		return KEPT_NO;
	const char *name = class_of(p);
	const enum kept kind = name ? shared_class(name) : KEPT_NO;
	return kind == KEPT_RESOURCE && size < RESOURCE_NAME + sizeof(char *) ? KEPT_NO : kind;
}

__attribute__((visibility("default"))) void _ZdlPvm(void *p, size_t size) // operator delete(void *, size_t)
{
#ifdef __aarch64__
	if (size == TEXTURE_SIZE && p && data_lo && !atomic_load_explicit(&turn_state, memory_order_relaxed)) {
		void *x28; // the caller's: this function has not touched it yet
		__asm__ volatile("mov %0, x28" : "=r"(x28));
		const uint32_t *ra = __builtin_return_address(0);
		const char *own = texture_release(ra, p, size) ? release_start(ra, x28, data_lo, data_hi) : NULL;
		int none = 0;
		if (own && atomic_compare_exchange_strong(&turn_state, &none, 1)) {
			turn_take(&turn, x28, (release_fn)(uintptr_t)own, release_texture, data_lo, data_hi);
			atomic_store(&turn_state, 2);
			fprintf(stderr, "quest1_texhold: the clients' textures wait for the render thread\n");
		}
	}
#endif
	delete_or_hold(p, p && data_lo ? kind_of(p, size, __builtin_return_address(0)) : KEPT_NO);
}
