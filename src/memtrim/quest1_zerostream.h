// quest1_zerostream.h: Steam's two message streams take memory as they are used, not 50 MB at once.
//
// Steam's client and its browser process talk through two rings of 25 MB in /dev/shm. The browser makes them (CSharedMemStream in
// steamwebhelper: shm_open, ftruncate, mmap) and then writes zeros over the whole of each, which are zeros already: 2 x 25 MB in memory from
// Steam's start on, of which the messages had used 0.2 and 0.7 MB after a quarter of an hour (2026-12-27). A game later pushes the zeros out
// into zram, where they cost nothing, page by page.
//
// So a large memset to zero in steamwebhelper itself (no library's) asks the kernel for the same thing instead: MADV_REMOVE gives a shared
// mapping's pages back, and they read as zeros. On any other memory the kernel refuses that, and the real memset runs.
#pragma once

#include <elf.h>
#include <link.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define ZEROSTREAM_MIN (4u << 20)

#if defined(__aarch64__)
#define ZEROSTREAM_SLOT R_AARCH64_JUMP_SLOT
#elif defined(__x86_64__)
#define ZEROSTREAM_SLOT R_X86_64_JUMP_SLOT // (the test, on a PC)
#endif

static void *(*zerostream_real)(void *, int, size_t) = memset; // what the program's slot held

static void *zerostream_memset(void *p, int c, size_t n)
{
	if (c == 0 && n >= ZEROSTREAM_MIN) {
		const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE), at = (uintptr_t)p, end = at + n;
		const uintptr_t from = (at + page - 1) & ~(page - 1), to = end & ~(page - 1);
		if (madvise((void *)from, to - from, MADV_REMOVE) == 0) {
			zerostream_real(p, 0, from - at);
			zerostream_real((void *)to, 0, end - to);
			return p;
		}
	}
	return zerostream_real(p, c, n);
}

#ifdef ZEROSTREAM_SLOT
//! The first object is the program: its own slot for memset. The loader has made the slots read-only by now (BIND_NOW).
static int zerostream_in_program(struct dl_phdr_info *o, size_t size, void *found)
{
	(void)size;
	const ElfW(Dyn) *d = NULL;
	for (int i = 0; i < o->dlpi_phnum; i++)
		if (o->dlpi_phdr[i].p_type == PT_DYNAMIC)
			d = (const ElfW(Dyn) *)(o->dlpi_addr + o->dlpi_phdr[i].p_vaddr);
	uintptr_t rel = 0, sym = 0, str = 0;
	size_t relsize = 0;
	int64_t type = 0;
	for (; d && d->d_tag != DT_NULL; d++) {
		if (d->d_tag == DT_JMPREL)
			rel = d->d_un.d_ptr;
		else if (d->d_tag == DT_PLTRELSZ)
			relsize = d->d_un.d_val;
		else if (d->d_tag == DT_PLTREL)
			type = (int64_t)d->d_un.d_val;
		else if (d->d_tag == DT_SYMTAB)
			sym = d->d_un.d_ptr;
		else if (d->d_tag == DT_STRTAB)
			str = d->d_un.d_ptr;
	}
	if (!rel || !sym || !str || type != DT_RELA)
		return 1;
	const ElfW(Rela) *r = (const ElfW(Rela) *)rel;
	for (size_t i = 0; i < relsize / sizeof(*r); i++) {
		const ElfW(Sym) *s = (const ElfW(Sym) *)sym + ELF64_R_SYM(r[i].r_info);
		if (ELF64_R_TYPE(r[i].r_info) != ZEROSTREAM_SLOT || strcmp((const char *)str + s->st_name, "memset"))
			continue;
		void **const slot = (void **)(o->dlpi_addr + r[i].r_offset);
		const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE);
		void *const start = (void *)((uintptr_t)slot & ~(page - 1));
		if (mprotect(start, page, PROT_READ | PROT_WRITE) == 0) {
			*(void **)&zerostream_real = *slot;
			__atomic_store_n(slot, (void *)zerostream_memset, __ATOMIC_RELEASE);
			mprotect(start, page, PROT_READ);
			*(int *)found = 1;
		}
	}
	return 1; // no further object
}
#endif

//! Whether the program's memset is ours from now on. A steamwebhelper that is built otherwise keeps its own.
static inline int zerostream_init(void)
{
	int found = 0;
#ifdef ZEROSTREAM_SLOT
	dl_iterate_phdr(zerostream_in_program, &found);
#endif
	return found;
}
