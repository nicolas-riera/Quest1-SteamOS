/*
 * Emulate ARMv8.1 LSE atomics (and ARMv8.3 LDAPR) for EL0 on ARMv8.0 CPUs.
 *
 * The Kryo 280 (MSM8998) is ARMv8.0, while Valve's arm64 Steam client is built
 * for ARMv8.1+ and uses LSE atomics unconditionally. Those encodings are
 * unallocated on ARMv8.0 and trap as undefined instructions; this code performs
 * the same operation with exclusive load/store (ldaxr/stlxr) on the user
 * address and skips the instruction. Every variant is given acquire+release
 * semantics, which is at least as strong as the original.
 *
 * call_undef_hook (traps.c, lse-fast-undef.patch) calls lse_emul_fast for every
 * AArch64 EL0 undefined instruction, before its own read of the instruction,
 * its global undef_lock and its hook list. The whole trap runs in one user
 * access window: this kernel has software PAN (ARM64_SW_TTBR0_PAN, the Kryo 280
 * has no PAN), so each window switches TTBR0 twice, each time with an isb. With
 * a window for the instruction's read, one for the value's and one for the
 * exclusive loop, those isbs were ~55 % of a trap (2026-11-30, perf on a big
 * core: an emulated ldaddal took ~750 ns, a getppid ~245 ns). Nothing in the
 * window sleeps but the page faults that copy_*_user take as well; faults are
 * caught by the exception table and signalled once the window is closed.
 *
 * Steam's and SteamVR's process-shared mutexes take a casal to lock and a
 * swpal to unlock: ~100,000 traps a second with SteamVR idle.
 *
 * Trapped instructions are counted in /sys/module/lse_emul/parameters/count.
 */

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/percpu.h>
#include <linux/sched.h>
#include <linux/uaccess.h>
#include <asm/ptrace.h>
#include <asm/system_misc.h>
#include <asm/traps.h>
#include <asm/uaccess.h>

#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "lse_emul."

/* per CPU: one shared counter bounced its cache line between the cores at every trap */
static DEFINE_PER_CPU(unsigned long, lse_count);

static int count_get(char *buf, const struct kernel_param *kp)
{
	unsigned long sum = 0;
	int cpu;

	for_each_possible_cpu(cpu)
		sum += per_cpu(lse_count, cpu);
	return sprintf(buf, "%lu\n", sum);
}

static const struct kernel_param_ops count_ops = {
	.get = count_get,
};
module_param_cb(count, &count_ops, NULL, 0444);

/* what an emulation returns: done, not an instruction of ours, or a fault at the address it gives */
enum { LSE_DONE, LSE_NOT_OURS, LSE_FAULT, LSE_ALIGN };

/*
 * The helpers below run inside the user access window (uaccess_enable). Each
 * returns 0 or -EFAULT.
 */

/* A plain load: aligned, so single-copy atomic. */
#define USER_LOAD(name, sfx, w, type)						\
static int name(unsigned long addr, type *v)					\
{										\
	u64 val = 0;								\
	int ret = 0;								\
										\
	asm volatile(								\
	"1:	ldr" sfx "	%" w "[val], [%[addr]]\n"				\
	"2:\n"									\
	"	.pushsection .fixup,\"ax\"\n"					\
	"	.align	2\n"							\
	"3:	mov	%w[ret], %w[efault]\n"					\
	"	b	2b\n"							\
	"	.popsection\n"							\
	_ASM_EXTABLE(1b, 3b)							\
	: [val] "=&r" (val), [ret] "+r" (ret)					\
	: [addr] "r" (addr), [efault] "i" (-EFAULT)				\
	: "memory");								\
	*v = (type)val;								\
	return ret;								\
}

USER_LOAD(user_load8, "b", "w", u64)
USER_LOAD(user_load16, "h", "w", u64)
USER_LOAD(user_load32, "", "w", u64)
USER_LOAD(user_load64, "", "x", u64)
USER_LOAD(user_insn, "", "w", u32)

static int user_load(unsigned int size, unsigned long addr, u64 *val)
{
	switch (size) {
	case 0: return user_load8(addr, val);
	case 1: return user_load16(addr, val);
	case 2: return user_load32(addr, val);
	default: return user_load64(addr, val);
	}
}

/*
 * One compare-and-swap: if *p == old, store new. *cur gets the value seen.
 * Retries only when the exclusive store fails.
 */
#define USER_CMPXCHG(name, sfx, w)						\
static int name(unsigned long addr, u64 old, u64 new, u64 *cur)		\
{										\
	u64 val = 0;								\
	unsigned int tmp;							\
	int ret = 0;								\
										\
	asm volatile(								\
	"1:	ldaxr" sfx "	%" w "[val], [%[addr]]\n"			\
	"	cmp	%" w "[val], %" w "[old]\n"				\
	"	b.ne	3f\n"							\
	"2:	stlxr" sfx "	%w[tmp], %" w "[new], [%[addr]]\n"		\
	"	cbnz	%w[tmp], 1b\n"						\
	"3:\n"									\
	"	.pushsection .fixup,\"ax\"\n"					\
	"	.align	2\n"							\
	"4:	mov	%w[ret], %w[efault]\n"					\
	"	b	3b\n"							\
	"	.popsection\n"							\
	_ASM_EXTABLE(1b, 4b)							\
	_ASM_EXTABLE(2b, 4b)							\
	: [val] "=&r" (val), [tmp] "=&r" (tmp), [ret] "+r" (ret)		\
	: [addr] "r" (addr), [old] "r" (old), [new] "r" (new),			\
	  [efault] "i" (-EFAULT)						\
	: "cc", "memory");							\
	*cur = val;								\
	return ret;								\
}

USER_CMPXCHG(user_cmpxchg8, "b", "w")
USER_CMPXCHG(user_cmpxchg16, "h", "w")
USER_CMPXCHG(user_cmpxchg32, "", "w")
USER_CMPXCHG(user_cmpxchg64, "", "x")

/*
 * 128-bit compare-and-swap for CASP with 64-bit registers. This CPU's ldaxp reads each half by itself: the two are of
 * one moment only once an exclusive store has succeeded after it. So what does not match is written back as it was read
 * (issue #297); without it another CPU's write in between gave the program half of the old value and half of the new.
 */
static int user_cmpxchg128(unsigned long addr, u64 old_lo, u64 old_hi, u64 new_lo, u64 new_hi, u64 *cur_lo,
			   u64 *cur_hi)
{
	u64 lo = 0, hi = 0;
	unsigned int tmp;
	int ret = 0;

	asm volatile(
	"1:	ldaxp	%[lo], %[hi], [%[addr]]\n"
	"	cmp	%[lo], %[olo]\n"
	"	ccmp	%[hi], %[ohi], #0, eq\n"
	"	b.ne	5f\n"
	"2:	stlxp	%w[tmp], %[nlo], %[nhi], [%[addr]]\n"
	"	cbnz	%w[tmp], 1b\n"
	"	b	3f\n"
	"5:	stlxp	%w[tmp], %[lo], %[hi], [%[addr]]\n"
	"	cbnz	%w[tmp], 1b\n"
	"3:\n"
	"	.pushsection .fixup,\"ax\"\n"
	"	.align	2\n"
	"4:	mov	%w[ret], %w[efault]\n"
	"	b	3b\n"
	"	.popsection\n"
	_ASM_EXTABLE(1b, 4b)
	_ASM_EXTABLE(2b, 4b)
	_ASM_EXTABLE(5b, 4b)
	: [lo] "=&r" (lo), [hi] "=&r" (hi), [tmp] "=&r" (tmp), [ret] "+r" (ret)
	: [addr] "r" (addr), [olo] "r" (old_lo), [ohi] "r" (old_hi), [nlo] "r" (new_lo), [nhi] "r" (new_hi),
	  [efault] "i" (-EFAULT)
	: "cc", "memory");
	*cur_lo = lo;
	*cur_hi = hi;
	return ret;
}

static int user_cmpxchg(unsigned int size, unsigned long addr, u64 old, u64 new, u64 *cur)
{
	switch (size) {
	case 0: return user_cmpxchg8(addr, old, new, cur);
	case 1: return user_cmpxchg16(addr, old, new, cur);
	case 2: return user_cmpxchg32(addr, old, new, cur);
	default: return user_cmpxchg64(addr, old, new, cur);
	}
}

static inline u64 size_mask(unsigned int size)
{
	return size == 3 ? ~0ULL : (1ULL << (8 << size)) - 1;
}

static inline s64 sign_extend(u64 v, unsigned int size)
{
	unsigned int shift = 64 - (8 << size);

	return (s64)(v << shift) >> shift;
}

static inline u64 get_reg(struct pt_regs *regs, unsigned int n)
{
	return n == 31 ? 0 : regs->regs[n]; /* register 31 is XZR here */
}

static inline void set_reg(struct pt_regs *regs, unsigned int n, u64 v)
{
	if (n != 31)
		regs->regs[n] = v;
}

static inline unsigned long base_addr(struct pt_regs *regs, unsigned int n)
{
	return n == 31 ? regs->sp : regs->regs[n]; /* register 31 is SP as a base */
}

/*
 * The address comes from the program's register, and the accesses above are made at EL1: without this check any
 * process read and wrote the kernel's memory with an atomic on a kernel address (2026-12-22). The tag of a tagged
 * user pointer is ignored, as the CPU does (untagged_addr); the access itself keeps it.
 */
static inline bool user_range(unsigned long addr, unsigned int bytes)
{
	return access_ok(VERIFY_WRITE, (void __user *)untagged_addr(addr), bytes);
}

static u64 alu(unsigned int o3opc, u64 old, u64 v, unsigned int size)
{
	switch (o3opc) {
	case 0x0: return old + v;			/* LDADD */
	case 0x1: return old & ~v;			/* LDCLR */
	case 0x2: return old ^ v;			/* LDEOR */
	case 0x3: return old | v;			/* LDSET */
	case 0x4: return sign_extend(old, size) > sign_extend(v, size) ? old : v;	/* LDSMAX */
	case 0x5: return sign_extend(old, size) < sign_extend(v, size) ? old : v;	/* LDSMIN */
	case 0x6: return old > v ? old : v;		/* LDUMAX */
	case 0x7: return old < v ? old : v;		/* LDUMIN */
	default:  return v;				/* SWP (o3=1, opc=000) */
	}
}

/* LD<op>, ST<op> (Rt = XZR), SWP and LDAPR: size 111 0 00 A R 1 Rs o3 opc 00 Rn Rt */
static int emulate_atomic(struct pt_regs *regs, u32 insn, unsigned long *fault_addr)
{
	unsigned int size = insn >> 30, rs = (insn >> 16) & 31, rn = (insn >> 5) & 31, rt = insn & 31;
	unsigned int o3opc = (insn >> 12) & 15;
	unsigned long addr = base_addr(regs, rn);
	u64 mask = size_mask(size), v = get_reg(regs, rs) & mask, guess = 0, cur;

	if (o3opc > 0x8 && o3opc != 0xc)
		return LSE_NOT_OURS;		/* unallocated */
	if (o3opc == 0xc && rs != 31)
		return LSE_NOT_OURS;
	*fault_addr = addr;
	if (!user_range(addr, 1U << size))
		return LSE_FAULT;
	if (addr & ((1UL << size) - 1))
		return LSE_ALIGN;

	if (o3opc == 0xc) {			/* LDAPR (ARMv8.3): a load-acquire */
		/* an aligned single load is single-copy atomic; the barrier gives acquire */
		if (user_load(size, addr, &cur))
			return LSE_FAULT;
		smp_mb();
	} else {
		/*
		 * Start from the value in memory rather than 0: with a guess of 0 almost every
		 * operation took two exclusive loops (the first compare fails and returns the value).
		 */
		if (user_load(size, addr, &guess))
			return LSE_FAULT;
		for (;;) {
			if (user_cmpxchg(size, addr, guess, alu(o3opc, guess, v, size) & mask, &cur))
				return LSE_FAULT;
			if (cur == guess)
				break;
			guess = cur;
		}
	}
	set_reg(regs, rt, cur);
	return LSE_DONE;
}

/* CAS{A,L,AL}{B,H}: size 001000 1 L 1 Rs o0 11111 Rn Rt */
static int emulate_cas(struct pt_regs *regs, u32 insn, unsigned long *fault_addr)
{
	unsigned int size = insn >> 30, rs = (insn >> 16) & 31, rn = (insn >> 5) & 31, rt = insn & 31;
	unsigned long addr = base_addr(regs, rn);
	u64 mask = size_mask(size), cur;

	*fault_addr = addr;
	if (!user_range(addr, 1U << size))
		return LSE_FAULT;
	if (addr & ((1UL << size) - 1))
		return LSE_ALIGN;
	if (user_cmpxchg(size, addr, get_reg(regs, rs) & mask, get_reg(regs, rt) & mask, &cur))
		return LSE_FAULT;
	set_reg(regs, rs, cur);
	return LSE_DONE;
}

/* CASP{A,L,AL}: 0 sz 001000 0 L 1 Rs o0 11111 Rn Rt, Rs and Rt even (pairs) */
static int emulate_casp(struct pt_regs *regs, u32 insn, unsigned long *fault_addr)
{
	unsigned int sz = (insn >> 30) & 1, rs = (insn >> 16) & 31, rn = (insn >> 5) & 31, rt = insn & 31;
	unsigned long addr = base_addr(regs, rn);
	u64 cur, hi;

	if ((rs & 1) || (rt & 1))
		return LSE_NOT_OURS;
	*fault_addr = addr;
	if (!user_range(addr, sz ? 16 : 8))
		return LSE_FAULT;
	if (addr & (sz ? 15 : 7))
		return LSE_ALIGN;
	if (sz) {
		if (user_cmpxchg128(addr, get_reg(regs, rs), get_reg(regs, rs + 1), get_reg(regs, rt),
				    get_reg(regs, rt + 1), &cur, &hi))
			return LSE_FAULT;
		set_reg(regs, rs, cur);
		set_reg(regs, rs + 1, hi);
	} else {
		u64 old = (get_reg(regs, rs) & 0xffffffff) | get_reg(regs, rs + 1) << 32;
		u64 new = (get_reg(regs, rt) & 0xffffffff) | get_reg(regs, rt + 1) << 32;

		if (user_cmpxchg64(addr, old, new, &cur))
			return LSE_FAULT;
		set_reg(regs, rs, cur & 0xffffffff);
		set_reg(regs, rs + 1, cur >> 32);
	}
	return LSE_DONE;
}

#define EL0_A64_MASK (PSR_MODE32_BIT | PSR_MODE_MASK)

static const struct {
	u32 mask, val;
	int (*fn)(struct pt_regs *regs, u32 insn, unsigned long *fault_addr);
} lse_insns[] = {
	{ 0x3f200c00, 0x38200000, emulate_atomic },
	{ 0x3fa07c00, 0x08a07c00, emulate_cas },
	{ 0xbfa07c00, 0x08207c00, emulate_casp },
};

/*
 * For every AArch64 EL0 undefined instruction (call_undef_hook, traps.c). Returns 0 when the
 * instruction was emulated or a signal was sent for it, 1 to let the normal hook path handle it.
 */
int lse_emul_fast(struct pt_regs *regs)
{
	unsigned long fault_addr = 0;
	int i, ret = LSE_NOT_OURS;
	u32 insn;

	if ((regs->pstate & EL0_A64_MASK) != PSR_MODE_EL0t)
		return 1;

	uaccess_enable();
	if (!user_insn(instruction_pointer(regs), &insn)) {
		insn = le32_to_cpu(insn);
		for (i = 0; i < ARRAY_SIZE(lse_insns); i++)
			if ((insn & lse_insns[i].mask) == lse_insns[i].val) {
				ret = lse_insns[i].fn(regs, insn, &fault_addr);
				break;
			}
	}
	uaccess_disable();

	switch (ret) {
	case LSE_DONE:
		this_cpu_inc(lse_count);
		regs->pc += 4;
		return 0;
	case LSE_FAULT:
	case LSE_ALIGN: {
		siginfo_t info;

		info.si_signo = ret == LSE_ALIGN ? SIGBUS : SIGSEGV;
		info.si_errno = 0;
		info.si_code = ret == LSE_ALIGN ? BUS_ADRALN : SEGV_ACCERR;
		info.si_addr = (void __user *)fault_addr;
		arm64_notify_die("LSE emulation: bad user access", regs, &info, 0);
		return 0;
	}
	default:
		return 1;
	}
}

static int __init lse_emul_init(void)
{
	pr_info("lse_emul: emulating ARMv8.1 LSE atomics and LDAPR for user space\n");
	return 0;
}
core_initcall(lse_emul_init);
