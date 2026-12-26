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
#include <asm/esr.h>
#include <asm/ptrace.h>
#include <asm/sysreg.h>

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
 * do_sysinstr (traps.c) calls this for every EL0 MSR/MRS. Returns 0 when the
 * read was emulated, 1 to leave the trap as it was (SIGILL).
 */
int cpuid_emul_sys64(unsigned int esr, struct pt_regs *regs)
{
	u32 id, rt;
	u64 val;

	if (!user_mode(regs))
		return 1;
	if ((esr & ESR_ELx_SYS64_ISS_DIR_MASK) != ESR_ELx_SYS64_ISS_DIR_READ)
		return 1;

	id = sys_reg((esr & ESR_ELx_SYS64_ISS_OP0_MASK) >> ESR_ELx_SYS64_ISS_OP0_SHIFT,
		     (esr & ESR_ELx_SYS64_ISS_OP1_MASK) >> ESR_ELx_SYS64_ISS_OP1_SHIFT,
		     (esr & ESR_ELx_SYS64_ISS_CRN_MASK) >> ESR_ELx_SYS64_ISS_CRN_SHIFT,
		     (esr & ESR_ELx_SYS64_ISS_CRM_MASK) >> ESR_ELx_SYS64_ISS_CRM_SHIFT,
		     (esr & ESR_ELx_SYS64_ISS_OP2_MASK) >> ESR_ELx_SYS64_ISS_OP2_SHIFT);
	if (!is_emulated(id))
		return 1;

	val = read_id_reg(id);
	rt = (esr & ESR_ELx_SYS64_ISS_RT_MASK) >> ESR_ELx_SYS64_ISS_RT_SHIFT;
	if (rt != 31)
		regs->regs[rt] = val;
	regs->pc += 4;
	return 0;
}

static int __init cpuid_emul_init(void)
{
	pr_info("cpuid_emul: EL0 reads of the CPU ID registers\n");
	return 0;
}
core_initcall(cpuid_emul_init);
