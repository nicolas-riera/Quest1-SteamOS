// SPDX-License-Identifier: GPL-2.0
/*
 * a32_run: 32-bit ARM code inside a 64-bit process, for the oldest games of the Quest (docs/quest-games.md, "32-bit games").
 *
 * A thread of a 64-bit process gives its 32-bit registers (struct a32_state) to prctl(PR_A32_RUN, state) and goes on in AArch32,
 * in the same memory (its first 4 GB). It is back from the call, with the registers written, at the first of: a system call
 * (nothing of it is done here: the process answers it itself), an access that has no answer, an instruction that the CPU does not
 * know, a signal, or `halt` set before it began. The 64-bit registers wait here meanwhile.
 *
 * The vector registers are the CPU's own, the same in both states (D0-D31 are V0-V15): the caller loads and keeps them.
 */
#include <linux/compat.h>
#include <linux/kernel.h>
#include <linux/prctl.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <asm/a32_run.h>
#include <asm/mmu.h>
#include <asm/sysreg.h>

struct a32_host {
	struct user_pt_regs regs;	/* the 64-bit registers */
	unsigned long tpidr;
	struct a32_state __user *state;
};

/* thread.a32_uro while the thread is on the 32-bit side: its TPIDRURO, and this. Read as threads are switched, by any CPU and to the very end
 * of a thread, so it is not behind the pointer that a32_free() frees. */
#define A32_IN (1UL << 32)

/* What a 32-bit program may set itself, and the user mode */
#define A32_CPSR (COMPAT_PSR_N_BIT | COMPAT_PSR_Z_BIT | COMPAT_PSR_C_BIT | COMPAT_PSR_V_BIT | COMPAT_PSR_Q_BIT | \
		  COMPAT_PSR_GE_MASK | COMPAT_PSR_IT_MASK | COMPAT_PSR_T_BIT)

long a32_run(struct a32_state __user *state)
{
	struct pt_regs *regs = current_pt_regs();
	struct a32_host *h = current->thread.a32;
	struct a32_state s;
	int i;

	if (is_compat_task() || !system_supports_32bit_el0())
		return -EINVAL;
	if (!h) {
		h = kzalloc(sizeof(*h), GFP_KERNEL);
		if (!h)
			return -ENOMEM;
		current->thread.a32 = h;
	}
	if (copy_from_user(&s, state, sizeof(s)))
		return -EFAULT;
	/* Set by another thread, which sends a signal after it: seen here, or the signal is, on the way out */
	if (s.halt)
		return A32_SIGNAL;

	h->regs = regs->user_regs;
	h->state = state;
	for (i = 0; i < 15; i++)
		regs->regs[i] = s.r[i];
	for (; i < 31; i++)
		regs->regs[i] = 0;
	regs->sp = 0;
	regs->pc = s.r[15];
	regs->pstate = (s.cpsr & A32_CPSR) | COMPAT_PSR_MODE_USR;
	regs->syscallno = ~0UL;

	preempt_disable();
	h->tpidr = read_sysreg(tpidr_el0);
	current->thread.a32_uro = A32_IN | s.tpidruro;
	write_sysreg(s.tpidrurw, tpidr_el0);
	write_sysreg(s.tpidruro, tpidrro_el0);
	preempt_enable();
	return regs->regs[0];	/* the way out of a system call writes it there */
}

/* Back to the 64-bit side, if this thread is on the other one */
bool a32_leave(struct pt_regs *regs, int why, unsigned int esr, unsigned long far)
{
	struct a32_host *h = current->thread.a32;
	struct a32_state s;
	int i;

	if (likely(!compat_user_mode(regs)) || is_compat_task() || !h || !current->thread.a32_uro)
		return false;
	for (i = 0; i < 15; i++)
		s.r[i] = regs->regs[i];
	s.r[15] = regs->pc;
	s.cpsr = regs->pstate & A32_CPSR;
	s.esr = esr;
	s.far = far;

	preempt_disable();
	s.tpidrurw = read_sysreg(tpidr_el0);
	s.tpidruro = (u32)current->thread.a32_uro;
	current->thread.a32_uro = 0;
	write_sysreg(h->tpidr, tpidr_el0);
	if (!arm64_kernel_unmapped_at_el0())
		write_sysreg(0, tpidrro_el0);
	preempt_enable();

	regs->user_regs = h->regs;
	regs->regs[0] = why;
	regs->syscallno = ~0UL;
	if (copy_to_user(h->state, &s, offsetof(struct a32_state, halt)))
		force_sig(SIGSEGV, current);
	return true;
}

/* entry.S: a 32-bit system call of a thread of a 64-bit process */
asmlinkage void a32_svc(struct pt_regs *regs)
{
	if (!a32_leave(regs, A32_SVC, 0, 0))
		force_sig(SIGILL, current);
}

void a32_free(struct task_struct *dead)
{
	kfree(dead->thread.a32);
	dead->thread.a32 = NULL;
}
