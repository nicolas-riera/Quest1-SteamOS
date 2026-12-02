// Part of libquest1_memtrim.so: a double free in Steam's webhelper when a VR overlay browser closes.
//
// Found 2026-12-02 (docs/steam-gpu.md, "A streamed game's close crashed Steam's browser process"). steamwebhelper
// (client build 1794536281) keeps, for each browser drawn into a SteamVR overlay, a 12-byte holder of the OpenGL
// texture it uploads the page through ({texture id, width, height}, browser +1408). Destroying the overlay
// (steamwebhelper 0x242e08 -> 0x242a38) frees that holder (0x246a88: glDeleteTextures, then operator delete) without
// clearing the pointer, and the browser's destruction frees it again through the same function (0x23fef0 -> 0x246a88,
// seen with gdb: the same pointer freed from both). The second free breaks glibc's heap, and the browser process
// aborts in malloc a moment later, anywhere ("smallbin double linked list corrupted", "corrupted double-linked list"),
// most often inside the Adreno driver under vrclient's next overlay upload.
//
// Steam's web UI makes such an overlay browser for each running game only when it believes it runs under gamescope
// (the answer src/gamescopeid gives for the quick menu's Performance tab): closing a game streamed from a PC then
// crashed the browser 7 times out of 7. On the Steam Frame the holder is never made: there steamwebhelper runs with
// --prefer-gamescope-composer-vr, and gamescope composes the overlays (0x240140 returns before any upload).
//
// Valve's binary is not changed. free() is wrapped here: a free whose return address is the one in the holder's free
// function (right after its operator delete, which branches straight to free) is not done, and the holder's texture
// id is zeroed, so that the second pass deletes texture 0 (ignored by OpenGL) and frees nothing. A holder is freed
// when its overlay closes or changes size: 12 bytes kept each time. The instructions around that return address are
// checked once at the start; any other build of steamwebhelper leaves free() untouched.
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void __libc_free(void *p);

static uintptr_t holder_free_ra; // the return address of the holder's operator delete, 0: not this build

// steamwebhelper 0x246ac4: mov x1, #12; mov x0, x19; bl <operator delete(void*, size_t)>; mov x0, x20
#define HOLDER_FREE_AT 0x246ac4
static const uint32_t holder_free_code[] = {0xd2800181, 0xaa1303e0, 0x9411bcb9, 0xaa1403e0};

static int main_base(struct dl_phdr_info *info, size_t size, void *out)
{
	(void)size;
	*(uintptr_t *)out = info->dlpi_addr; // the first object is the program itself
	return 1;
}

//! Called by the library's constructor in steamwebhelper processes.
static void overlayholder_init(void)
{
	uintptr_t base = 0;
	dl_iterate_phdr(main_base, &base);
	if (!base)
		return;
	if (memcmp((const void *)(base + HOLDER_FREE_AT), holder_free_code, sizeof(holder_free_code)) != 0) {
		fprintf(stderr, "q1-memtrim: steamwebhelper is another build: overlay holder guard off\n");
		return;
	}
	holder_free_ra = base + HOLDER_FREE_AT + 12;
}

__attribute__((visibility("default"))) void free(void *p)
{
	if (__builtin_expect(holder_free_ra != 0, 0) && (uintptr_t)__builtin_return_address(0) == holder_free_ra) {
		static unsigned logged;
		if (p) {
			*(volatile uint32_t *)p = 0; // the texture id: a second glDeleteTextures deletes nothing
			if (logged < 10) {
				logged++;
				fprintf(stderr, "q1-memtrim: overlay texture holder %p kept (steamwebhelper frees it twice)\n", p);
			}
		}
		return;
	}
	__libc_free(p);
}
