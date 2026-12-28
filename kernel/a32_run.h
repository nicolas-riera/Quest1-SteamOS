/* SPDX-License-Identifier: GPL-2.0 */
/* 32-bit code inside a 64-bit process: arch/arm64/kernel/a32_run.c */
#ifndef __ASM_A32_RUN_H
#define __ASM_A32_RUN_H
#include <linux/types.h>

#define PR_A32_RUN	0x51314133	/* "Q1A3": ours alone */

/* What the call returns; below 0: it did not begin */
enum { A32_SVC = 1, A32_SIGNAL, A32_FAULT, A32_UNDEFINED };

struct a32_state {
	__u32 r[16];		/* r15: pc, whose thumb bit is in cpsr */
	__u32 cpsr;
	__u32 tpidrurw, tpidruro;
	__u32 esr;		/* of a fault, */
	__u64 far;		/* and its address */
	__u32 halt;		/* read as it begins, never written */
	__u32 pad;
};

struct pt_regs;
struct task_struct;
long a32_run(struct a32_state __user *state);
bool a32_leave(struct pt_regs *regs, int why, unsigned int esr, unsigned long far);
unsigned long a32_tpidruro(struct task_struct *t);
void a32_free(struct task_struct *dead);
#endif
