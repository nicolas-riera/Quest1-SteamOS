// What a 64-bit game asks of Android's C library most, as its own code (docs/quest-games.md, "What a game asks of the C library"). A call into the
// engine keeps and brings back some forty registers and the floating point's state, 0.1 to 0.3 us, for functions of three instructions: Phantom:
// Covert Ops made 37 million in the 30 s of its start, half of them toupper, a quarter locks that were free (2026-12-29). guest_a64.cpp gives
// these to the game. What is rare (a lock that somebody holds, a letter that is not ASCII) goes on to the engine's own function with the
// arguments as they came: ONWARD, at the end of a routine, where guest_a64.cpp puts its address. Position independent; one routine a function
// symbol; only x9 to x17 and the arguments' registers are used. tests/test_encore_a64.py runs them.
// SPDX-License-Identifier: GPL-3.0-or-later
	.arch armv8-a
	.text

	.macro routine name
	.p2align 2
	.type \name, %function
\name:
	.endm
	.macro done name
	.size \name, . - \name
	.endm
	.macro onward
9:	ldr	x17, 8f
	br	x17
8:	.quad	0
	.endm

// The words that the engine keeps at the end of the page behind pthread_self() (guest_a64.cpp): the thread's tid
	.equ	TID, 0xff4
	.macro	tid reg
	mrs	x9, tpidr_el0
	ldr	x9, [x9, #8]
	ldr	\reg, [x9, #TID]
	.endm

	routine gettid
	tid	w10
	cbz	w10, 9f
	mov	w0, w10
	ret
	onward
	done gettid

// threads.cpp, struct Mutex: +0 bits 0-1 the state (0 free, 1 held, 2 held and waited for), 14-15 its type (0 normal, 1 recursive, 2 checked,
// 3 none; 0xffff: destroyed); +4 the owner's tid; +8 how often its owner has it
	.equ	OWNER, 4
	.equ	DEPTH, 8

// w10 = the thread, w11 = the state as it was read, w12 = the type; goes on at 2 with a lock that is held
	.macro	take
	cbz	x0, 9f
	tid	w10
	cbz	w10, 9f
1:	ldaxr	w11, [x0]
	and	w12, w11, #0xc000
	cmp	w12, #0xc000
	b.eq	7f
	tst	w11, #3
	b.ne	2f
	orr	w13, w11, #1
	stxr	w14, w13, [x0]
	cbnz	w14, 1b
	mov	w13, #1
	stp	w10, w13, [x0, #OWNER]
	mov	w0, #0
	ret
2:	clrex
	cmp	w12, #0x4000
	b.ne	6f
	ldp	w13, w14, [x0, #OWNER]
	cmp	w13, w10
	b.ne	6f
	adds	w14, w14, #1
	b.eq	9f
	str	w14, [x0, #DEPTH]
	mov	w0, #0
	ret
	.endm

	routine pthread_mutex_lock
	take
7:	clrex
6:
	onward
	done pthread_mutex_lock

	routine pthread_mutex_trylock
	take
6:	mov	w0, #16
	ret
7:	clrex
	onward
	done pthread_mutex_trylock

	routine pthread_mutex_unlock
	cbz	x0, 9f
	ldr	w11, [x0]
	and	w12, w11, #0xc000
	cmp	w12, #0xc000
	b.eq	9f
	tst	w11, #3
	b.eq	9f
	ldp	w13, w14, [x0, #OWNER]
	cbz	w12, 3f			// a normal lock is anybody's to give back
	tid	w10
	cbz	w10, 9f
	cmp	w13, w10
	b.ne	9f
	cmp	w12, #0x4000
	b.ne	3f
	cmp	w14, #1
	b.ls	3f
	sub	w14, w14, #1
	str	w14, [x0, #DEPTH]
	mov	w0, #0
	ret
3:	and	w15, w11, #3		// waited for: somebody to wake, the engine's
	cmp	w15, #1
	b.ne	9f
	str	wzr, [x0, #OWNER]	// before it is free: the next one writes its own there
	and	w15, w11, #~3
4:	ldxr	w16, [x0]
	cmp	w16, w11
	b.ne	5f
	stlxr	w14, w15, [x0]
	cbnz	w14, 4b
	mov	w0, #0
	ret
5:	clrex				// somebody waits since: it is ours still, for the engine to give back
	str	w13, [x0, #OWNER]
	onward
	done pthread_mutex_unlock

	.macro	letter_to from
	sub	w9, w0, #\from
	cmp	w9, #26
	eor	w10, w0, #0x20
	csel	w0, w10, w0, lo
	ret
	.endm
	routine toupper
	letter_to 'a'
	done toupper
	routine tolower
	letter_to 'A'
	done tolower

	.macro	is_alpha
	orr	w9, w0, #0x20
	sub	w9, w9, #'a'
	cmp	w9, #26
	cset	w0, lo
	ret
	.endm
	.macro	is_digit
	sub	w9, w0, #'0'
	cmp	w9, #10
	cset	w0, lo
	ret
	.endm
	.macro	is_digit_or last
	sub	w9, w0, #'0'
	orr	w10, w0, #0x20
	sub	w10, w10, #'a'
	cmp	w9, #10
	ccmp	w10, #\last, #0, hs
	cset	w0, ls
	ret
	.endm
	.macro	is_alnum
	is_digit_or 25
	.endm
	.macro	is_xdigit
	is_digit_or 5
	.endm
	.macro	is_space
	sub	w9, w0, #9
	sub	w10, w0, #' '
	cmp	w9, #4
	ccmp	w10, #0, #4, hi
	cset	w0, eq
	ret
	.endm
	.macro	is_upper
	sub	w9, w0, #'A'
	cmp	w9, #26
	cset	w0, lo
	ret
	.endm
	.macro	is_lower
	sub	w9, w0, #'a'
	cmp	w9, #26
	cset	w0, lo
	ret
	.endm

	.irp	class, alpha, digit, alnum, xdigit, space, upper, lower
	routine is\class
	is_\class
	done is\class
	routine isw\class
	cmp	w0, #128
	b.hs	9f
	is_\class
	onward
	done isw\class
	.endr

	routine towupper
	cmp	w0, #128
	b.hs	9f
	letter_to 'a'
	onward
	done towupper
	routine towlower
	cmp	w0, #128
	b.hs	9f
	letter_to 'A'
	onward
	done towlower

// The first 32 characters; the engine looks at the rest, many at once
	.macro	find_first load, step, sought
	mov	w11, #32
1:	\load	w10, [x0]
	cmp	w10, \sought
	b.eq	2f
	cbz	w10, 3f
	add	x0, x0, #\step
	subs	w11, w11, #1
	b.ne	1b
	b	9f
3:	mov	x0, #0
2:	ret
	.endm
	routine strchr
	and	w12, w1, #0xff
	find_first ldrb, 1, w12
	onward
	done strchr
	routine wcschr
	find_first ldr, 4, w1
	onward
	done wcschr

	routine isnan
	fcmp	d0, d0
	cset	w0, vs
	ret
	done isnan
	routine isnanf
	fcmp	s0, s0
	cset	w0, vs
	ret
	done isnanf

	.section .note.GNU-stack, "", %progbits
