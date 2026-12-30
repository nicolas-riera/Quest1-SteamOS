/* Each function of Steam's in steam_table.S comes here with its number in w17 and its arguments where the caller put them. They are laid out in a row for
 * steam_call_on(), which leaves the answer in their place: x0 to x8, d0 to d7, and where the rest of the arguments is */
	.text
	.globl steam_call
	.p2align 4
steam_call:
	stp x29, x30, [sp, #-160]!
	mov x29, sp
	stp x0, x1, [sp, #16]
	stp x2, x3, [sp, #32]
	stp x4, x5, [sp, #48]
	stp x6, x7, [sp, #64]
	str x8, [sp, #80]
	stp d0, d1, [sp, #88]
	stp d2, d3, [sp, #104]
	stp d4, d5, [sp, #120]
	stp d6, d7, [sp, #136]
	mov w0, w17
	add x1, sp, #16
	add x2, sp, #160
	bl steam_call_on
	ldp x0, x1, [sp, #16]
	ldr d0, [sp, #88]
	ldp x29, x30, [sp], #160
	ret
