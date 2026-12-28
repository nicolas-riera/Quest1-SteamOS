@ What a 32-bit game asks of Android's C library most, as its own code (docs/quest-games.md, "32-bit games"): a call into the engine is a system
@ call there, 0.4 us, and four in five were these (First Contact: 60 million in 80 s, 2026-12-28). guest_a32.cpp gives them to the game; what is
@ rare (a lock that somebody holds, copies that overlap) goes on to the engine as before: a branch to `slow`, the end of the routine, where
@ guest_a32.cpp puts the engine's own call. Position independent; one routine a function symbol. tests/test_encore_a32.py runs them.
@ SPDX-License-Identifier: GPL-3.0-or-later
	.syntax unified
	.arch armv8-a
	.fpu neon-fp-armv8
	.arm
	.text

	.macro routine name
	.type \name, %function
\name:
	.endm
	.macro done name
	.size \name, . - \name
	.endm

@ r0 = to, r1 = from, r2 = bytes; r0 stays. The registers are those of Android's own memcpy (r3, ip, d0-d7).
	.macro copy_forward
	mov	ip, r0
	subs	r2, r2, #64
	blt	2f
1:	pld	[r1, #256]
	vld1.8	{d0-d3}, [r1]!
	vld1.8	{d4-d7}, [r1]!
	subs	r2, r2, #64
	vst1.8	{d0-d3}, [ip]!
	vst1.8	{d4-d7}, [ip]!
	bge	1b
2:	tst	r2, #32
	beq	3f
	vld1.8	{d0-d3}, [r1]!
	vst1.8	{d0-d3}, [ip]!
3:	tst	r2, #16
	beq	4f
	vld1.8	{d0-d1}, [r1]!
	vst1.8	{d0-d1}, [ip]!
4:	tst	r2, #8
	beq	5f
	vld1.8	{d0}, [r1]!
	vst1.8	{d0}, [ip]!
5:	tst	r2, #4
	ldrne	r3, [r1], #4
	strne	r3, [ip], #4
	tst	r2, #2
	ldrhne	r3, [r1], #2
	strhne	r3, [ip], #2
	tst	r2, #1
	ldrbne	r3, [r1]
	strbne	r3, [ip]
	bx	lr
	.endm

@ r0 = to, r2 = bytes, q0 = the byte sixteen times
	.macro fill
	mov	ip, r0
	vmov	q1, q0
	subs	r2, r2, #32
	blt	2f
1:	subs	r2, r2, #32
	vst1.8	{d0-d3}, [ip]!
	bge	1b
2:	tst	r2, #16
	beq	3f
	vst1.8	{d0-d1}, [ip]!
3:	tst	r2, #8
	beq	4f
	vst1.8	{d0}, [ip]!
4:	tst	r2, #7
	bxeq	lr
	vmov	r3, s0
	tst	r2, #4
	strne	r3, [ip], #4
	tst	r2, #2
	strhne	r3, [ip], #2
	tst	r2, #1
	strbne	r3, [ip]
	bx	lr
	.endm

	routine memcpy
	copy_forward
	done memcpy

	@ forward is right unless the end of what is read is where the writing begins
	routine memmove
	sub	r3, r0, r1
	cmp	r3, r2
	blo	slow_memmove
	copy_forward
slow_memmove:
	done memmove

	routine memset
	vdup.8	q0, r1
	fill
	done memset

	routine aeabi_memset		@ (to, bytes, byte)
	vdup.8	q0, r2
	mov	r2, r1
	fill
	done aeabi_memset

	routine aeabi_memclr		@ (to, bytes)
	vmov.i32 q0, #0
	mov	r2, r1
	fill
	done aeabi_memclr

	routine memcmp
	subs	r2, r2, #4
	blo	2f
1:	ldr	r3, [r0], #4
	ldr	ip, [r1], #4
	cmp	r3, ip
	bne	4f
	subs	r2, r2, #4
	bhs	1b
2:	adds	r2, r2, #4
	beq	5f
3:	ldrb	r3, [r0], #1
	ldrb	ip, [r1], #1
	subs	r3, r3, ip
	movne	r0, r3
	bxne	lr
	subs	r2, r2, #1
	bne	3b
	b	5f
4:	rev	r3, r3
	rev	ip, ip
	cmp	r3, ip
	movhi	r0, #1
	mvnlo	r0, #0
	bx	lr
5:	mov	r0, #0
	bx	lr
	done memcmp

	@ whole words from the first aligned one: none crosses into a page that the string does not reach
	routine strlen
	mov	r1, r0
1:	tst	r1, #3
	beq	2f
	ldrb	r2, [r1], #1
	cmp	r2, #0
	bne	1b
	sub	r0, r1, r0
	sub	r0, r0, #1
	bx	lr
2:	movw	r3, #0x0101
	movt	r3, #0x0101
3:	ldr	r2, [r1], #4
	sub	ip, r2, r3
	bic	ip, ip, r2
	ands	ip, ip, r3, lsl #7
	beq	3b
	rev	ip, ip
	clz	ip, ip
	sub	r0, r1, r0
	sub	r0, r0, #4
	add	r0, r0, ip, lsr #3
	bx	lr
	done strlen

@ Letters without an accent; of the wide ones, the others are the engine's. (Journey of the Gods asks for 9 million capitals as it loads)
	routine toupper
	sub	r1, r0, #97
	cmp	r1, #25
	subls	r0, r0, #32
	bx	lr
	done toupper

	routine tolower
	sub	r1, r0, #65
	cmp	r1, #25
	addls	r0, r0, #32
	bx	lr
	done tolower

	routine towupper
	cmp	r0, #128
	bhs	slow_towupper
	sub	r1, r0, #97
	cmp	r1, #25
	subls	r0, r0, #32
	bx	lr
slow_towupper:
	done towupper

	routine towlower
	cmp	r0, #128
	bhs	slow_towlower
	sub	r1, r0, #65
	cmp	r1, #25
	addls	r0, r0, #32
	bx	lr
slow_towlower:
	done towlower

@ The words that the engine keeps at the end of the page behind pthread_self() (GuestThread::kA32WordsOffset): the thread's number in the
@ owner field of a lock, and its tid
	.equ	OWNER, 0xff0
	.equ	TID, 0xff4
	.macro	self reg
	mrc	p15, 0, \reg, c13, c0, 3
	ldr	\reg, [\reg, #4]
	.endm

	routine pthread_self
	self	r0
	bx	lr
	done pthread_self

	routine gettid
	self	r0
	ldr	r0, [r0, #TID]
	bx	lr
	done gettid

@ threads32.cpp, mutex_acquire: bits 0-1 the state (0 free, 1 held, 2 held and waited for), 2-12 how often more its owner has it, 13 shared
@ between processes, 14-15 its type (0 normal, 1 recursive, 2 checked, 3 none: destroyed), 16-31 the owner
	routine pthread_mutex_lock
	cmp	r0, #0
	beq	slow_lock
	self	ip
	ldr	ip, [ip, #OWNER]
1:	ldrex	r1, [r0]
	tst	r1, #0x2000
	bne	busy_lock
	and	r2, r1, #0xc000
	tst	r1, #3
	bne	2f
	cmp	r2, #0xc000
	beq	busy_lock
	orr	r2, r2, ip
	orr	r2, r2, #1
	strex	r3, r2, [r0]
	cmp	r3, #0
	bne	1b
	dmb	ish
	mov	r0, #0
	bx	lr
2:	cmp	r2, #0x4000		@ held: again by its owner, or the engine's
	bne	busy_lock
	eor	r3, r1, ip
	lsrs	r3, r3, #16
	bne	busy_lock
	movw	r3, #0x1ffc
	bics	r3, r3, r1
	beq	busy_lock
	add	r2, r1, #4
	strex	r3, r2, [r0]
	cmp	r3, #0
	bne	1b
	mov	r0, #0
	bx	lr
busy_lock:
	clrex
slow_lock:
	done pthread_mutex_lock

	routine pthread_mutex_unlock
	cmp	r0, #0
	beq	slow_unlock
	self	ip
	ldr	ip, [ip, #OWNER]
1:	ldrex	r1, [r0]
	tst	r1, #0x2000
	bne	busy_unlock
	ands	r2, r1, #0xc000
	beq	2f
	cmp	r2, #0xc000
	beq	busy_unlock
	eor	r3, r1, ip
	lsrs	r3, r3, #16
	bne	busy_unlock
	cmp	r2, #0x4000
	bne	2f
	movw	r3, #0x1ffc
	tst	r1, r3
	beq	2f
	tst	r1, #3
	beq	busy_unlock
	sub	r2, r1, #4
	strex	r3, r2, [r0]
	cmp	r3, #0
	bne	1b
	mov	r0, #0
	bx	lr
2:	and	r3, r1, #3		@ free: an error; waited for: somebody to wake
	cmp	r3, #1
	bne	busy_unlock
	stlex	r3, r2, [r0]
	cmp	r3, #0
	bne	1b
	mov	r0, #0
	bx	lr
busy_unlock:
	clrex
slow_unlock:
	done pthread_mutex_unlock

@ Each thread's values are behind its page: {the key's count when it was set, the value}, 16 bytes a key. The keys' counts, odd for a key that
@ is one, are in a table that the engine writes; its address takes the place of the word KEYS.
	.equ	KEYS, 0x5453594b
	routine pthread_getspecific
	cmp	r0, #256
	bhs	2f
	ldr	ip, 3f
	add	ip, ip, r0, lsl #2
	lda	ip, [ip]
	self	r3
	add	r3, r3, #4096
	add	r3, r3, r0, lsl #4
	ldr	r1, [r3]
	tst	ip, #1
	beq	1f
	cmp	r1, ip
	ldreq	r0, [r3, #8]
	bxeq	lr
1:	mov	r0, #0
	str	r0, [r3, #8]
	bx	lr
2:	mov	r0, #0
	bx	lr
3:	.word	KEYS
	done pthread_getspecific

	routine pthread_setspecific
	cmp	r0, #256
	bhs	2f
	ldr	ip, 3f
	add	ip, ip, r0, lsl #2
	lda	ip, [ip]
	tst	ip, #1
	beq	2f
	self	r3
	add	r3, r3, #4096
	add	r3, r3, r0, lsl #4
	mov	r2, #0
	str	r1, [r3, #8]
	str	r2, [r3, #12]
	str	ip, [r3]
	str	r2, [r3, #4]
	mov	r0, #0
	bx	lr
2:	mov	r0, #22			@ EINVAL
	bx	lr
3:	.word	KEYS
	done pthread_setspecific

@ Android's 32-bit calls have numbers with a point in the ordinary registers
	routine floorf
	vmov	s0, r0
	vrintm.f32 s0, s0
	vmov	r0, s0
	bx	lr
	done floorf

	routine ceilf
	vmov	s0, r0
	vrintp.f32 s0, s0
	vmov	r0, s0
	bx	lr
	done ceilf

	routine floor
	vmov	d0, r0, r1
	vrintm.f64 d0, d0
	vmov	r0, r1, d0
	bx	lr
	done floor

	routine ceil
	vmov	d0, r0, r1
	vrintp.f64 d0, d0
	vmov	r0, r1, d0
	bx	lr
	done ceil
