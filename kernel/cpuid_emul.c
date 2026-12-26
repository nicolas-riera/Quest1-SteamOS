/*
 * Emulate EL0 reads of the CPU ID registers (Linux 4.11, 77c97b4ee212).
 *
 * Wine and FEX read MIDR_EL1 and the ID_AA64* registers with MRS. On this 4.4
 * kernel those traps are SIGILL, HWCAP_CPUID is unset, and FEX then assumes
 * there is no AES, CRC32 or SHA, though the Kryo 280 has them
 * (docs/games-scouting.md). The values returned are the CPU's own, except
 * ID_AA64ISAR0.Atomic: LSE is emulated (lse_emul.c) and must not be announced
 * as a real feature.
 *
 * Only a test kernel has this (Q1_FEX=1 tools/build-boot.sh). A release does not.
 */

#include <linux/kernel.h>
#include <linux/init.h>
#include <asm/cputype.h>
#include <asm/ptrace.h>
#include <asm/sysreg.h>
#include <asm/traps.h>

#define SYS_MPIDR_SAFE_VAL	(1UL << 31)

static bool is_emulated(u32 id)
{
	u32 crm = (id >> 8) & 0xf;

	return ((id >> 19) & 3) == 3 &&
	       ((id >> 16) & 7) == 0 &&
	       ((id >> 12) & 0xf) == 0 &&
	       (crm == 0 || (crm >= 4 && crm <= 7));
}

static u64 read_id_reg(u32 id)
{
	switch (id) {
	case SYS_MIDR_EL1:
		return read_cpuid_id();
	case SYS_MPIDR_EL1:
		return SYS_MPIDR_SAFE_VAL;
	case SYS_REVIDR_EL1:
		return 0;
	case SYS_ID_PFR0_EL1:
		return read_cpuid(SYS_ID_PFR0_EL1);
	case SYS_ID_PFR1_EL1:
		return read_cpuid(SYS_ID_PFR1_EL1);
	case SYS_ID_DFR0_EL1:
		return read_cpuid(SYS_ID_DFR0_EL1);
	case SYS_ID_MMFR0_EL1:
		return read_cpuid(SYS_ID_MMFR0_EL1);
	case SYS_ID_MMFR1_EL1:
		return read_cpuid(SYS_ID_MMFR1_EL1);
	case SYS_ID_MMFR2_EL1:
		return read_cpuid(SYS_ID_MMFR2_EL1);
	case SYS_ID_MMFR3_EL1:
		return read_cpuid(SYS_ID_MMFR3_EL1);
	case SYS_ID_ISAR0_EL1:
		return read_cpuid(SYS_ID_ISAR0_EL1);
	case SYS_ID_ISAR1_EL1:
		return read_cpuid(SYS_ID_ISAR1_EL1);
	case SYS_ID_ISAR2_EL1:
		return read_cpuid(SYS_ID_ISAR2_EL1);
	case SYS_ID_ISAR3_EL1:
		return read_cpuid(SYS_ID_ISAR3_EL1);
	case SYS_ID_ISAR4_EL1:
		return read_cpuid(SYS_ID_ISAR4_EL1);
	case SYS_ID_ISAR5_EL1:
		return read_cpuid(SYS_ID_ISAR5_EL1);
	case SYS_ID_MMFR4_EL1:
		return read_cpuid(SYS_ID_MMFR4_EL1);
	case SYS_MVFR0_EL1:
		return read_cpuid(SYS_MVFR0_EL1);
	case SYS_MVFR1_EL1:
		return read_cpuid(SYS_MVFR1_EL1);
	case SYS_MVFR2_EL1:
		return read_cpuid(SYS_MVFR2_EL1);
	case SYS_ID_AA64PFR0_EL1:
		return read_cpuid(SYS_ID_AA64PFR0_EL1);
	case SYS_ID_AA64PFR1_EL1:
		return read_cpuid(SYS_ID_AA64PFR1_EL1);
	case SYS_ID_AA64DFR0_EL1:
		return read_cpuid(SYS_ID_AA64DFR0_EL1);
	case SYS_ID_AA64DFR1_EL1:
		return read_cpuid(SYS_ID_AA64DFR1_EL1);
	case SYS_ID_AA64ISAR0_EL1:
		/* Hide the emulated LSE atomics: userspace that trusts this field would emit them as real. */
		return read_cpuid(SYS_ID_AA64ISAR0_EL1) & ~(0xfULL << ID_AA64ISAR0_ATOMICS_SHIFT);
	case SYS_ID_AA64ISAR1_EL1:
		return read_cpuid(SYS_ID_AA64ISAR1_EL1);
	case SYS_ID_AA64MMFR0_EL1:
		return read_cpuid(SYS_ID_AA64MMFR0_EL1);
	case SYS_ID_AA64MMFR1_EL1:
		return read_cpuid(SYS_ID_AA64MMFR1_EL1);
	case SYS_ID_AA64MMFR2_EL1:
		return read_cpuid(SYS_ID_AA64MMFR2_EL1);
	default:
		/* IMPLEMENTATION DEFINED or reserved: 0, as Linux 4.11 */
		return 0;
	}
}

/*
 * An undef hook, as Linux 4.11 has it (its mrs_hook): below Armv8.4 an EL0 read of these registers comes as an
 * undefined instruction, not as a trapped system register access (ESR_ELx_EC_SYS64, do_sysinstr). Returns 0 when
 * the read was emulated, 1 to leave the instruction undefined (SIGILL).
 */
static int emulate_mrs(struct pt_regs *regs, u32 insn)
{
	u32 id = insn & 0x1fffe0; /* op0 to op2, where sys_reg() has them */
	u32 rt = insn & 0x1f;
	u64 val;

	if (!is_emulated(id))
		return 1;

	val = read_id_reg(id);
	if (rt != 31)
		regs->regs[rt] = val;
	regs->pc += 4;
	return 0;
}

static struct undef_hook mrs_hook = {
	.instr_mask = 0xfff80000, /* mrs xt, s3_0_... */
	.instr_val = 0xd5380000,
	.pstate_mask = PSR_MODE_MASK,
	.pstate_val = PSR_MODE_EL0t,
	.fn = emulate_mrs,
};

static int __init cpuid_emul_init(void)
{
	register_undef_hook(&mrs_hook);
	pr_info("cpuid_emul: EL0 reads of the CPU ID registers\n");
	return 0;
}
core_initcall(cpuid_emul_init);
