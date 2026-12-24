// quest1_bionic.h: what the layer's sources take from glibc and Android's C library lacks, or has under another name
// (quest1_android.c; Android 10 and up). On glibc, where the tests build the same file, only the headers.
#ifndef QUEST1_BIONIC_H
#define QUEST1_BIONIC_H

#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <linux/memfd.h>
#include <stdlib.h>
#include <unwind.h>

#define program_invocation_short_name getprogname()

// bionic has the function since Android 11, the kernel here the call (3.17); it is in every application's seccomp filter
// since then too, as each call bionic has a function for
static inline int q1_memfd_create(const char *name, unsigned flags) { return (int)syscall(__NR_memfd_create, name, flags); }
#define memfd_create q1_memfd_create

// <execinfo.h> came with Android 13. The layer's one use of it: which library asks for a big allocation
struct q1_bt
{
	void **out;
	int n, max;
};
static _Unwind_Reason_Code q1_bt_step(struct _Unwind_Context *c, void *arg)
{
	struct q1_bt *b = (struct q1_bt *)arg;
	uintptr_t ip = _Unwind_GetIP(c);
	if (ip && b->n < b->max)
		b->out[b->n++] = (void *)ip;
	return b->n < b->max ? _URC_NO_REASON : _URC_END_OF_STACK;
}
static inline int q1_backtrace(void **out, int max)
{
	struct q1_bt b = {out, 0, max};
	_Unwind_Backtrace(q1_bt_step, &b);
	return b.n;
}
#define backtrace q1_backtrace
#else
#include <execinfo.h>
#endif

#endif
