/*
 * EL0 reads of the CPU's ID registers, and HWCAP_CPUID (Linux 4.11, 77c97b4ee212, with the masks of fe4fbdbcddea).
 *
 * FEX and Wine read MIDR_EL1 and the ID_AA64* registers with MRS. Meta's 4.4 answers with SIGILL, and FEX then takes the Kryo 280 for a CPU without
 * AES, CRC32 and SHA (docs/games-scouting.md).
 *
 * With HWCAP_CPUID glibc, OpenSSL and others make such reads too, in every program, and choose code by them. So a value is not that of the CPU
 * the program is on: the Kryo 280 has two kinds, and a program moves between them. It is what all of them have in common (read_system_reg(): the
 * "safe" value that cpufeature.c keeps, the one HWCAP comes from), and of that only the fields that a HWCAP bit announces. Any other field reads
 * as its "not there" value, as Linux shows the fields it hides. MIDR_EL1 is the CPU's own, in Linux too.
 *
 * The emulated atomics (lse_emul.c) are not in these values: they come from the hardware.
 */

#include <linux/bug.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <asm/cpufeature.h>
#include <asm/cputype.h>
#include <asm/hwcap.h>
#include <asm/ptrace.h>
#include <asm/sysreg.h>
#include <asm/traps.h>

#define SYS_MPIDR_SAFE_VAL	(1UL << 31)

/*
 * The 4-bit fields that are shown: the HWCAP bit (this kernel's, HWCAP_x) that each needs, and the highest value that a bit of this kernel stands
 * for. A higher one is more than HWCAP says: SHA512 in SHA2, half precision in FP and ASIMD.
 */
static const struct {
	u32 reg;
	u8 shift;
	u8 max;
	unsigned long hwcap;
} shown[] __initconst = {
	{ SYS_ID_AA64ISAR0_EL1, ID_AA64ISAR0_AES_SHIFT, 2, HWCAP_AES }, /* 2: HWCAP_PMULL */
	{ SYS_ID_AA64ISAR0_EL1, ID_AA64ISAR0_SHA1_SHIFT, 1, HWCAP_SHA1 },
	{ SYS_ID_AA64ISAR0_EL1, ID_AA64ISAR0_SHA2_SHIFT, 1, HWCAP_SHA2 },
	{ SYS_ID_AA64ISAR0_EL1, ID_AA64ISAR0_CRC32_SHIFT, 1, HWCAP_CRC32 },
	{ SYS_ID_AA64ISAR0_EL1, ID_AA64ISAR0_ATOMICS_SHIFT, 2, HWCAP_ATOMICS },
	{ SYS_ID_AA64PFR0_EL1, ID_AA64PFR0_FP_SHIFT, 0, HWCAP_FP },
	{ SYS_ID_AA64PFR0_EL1, ID_AA64PFR0_ASIMD_SHIFT, 0, HWCAP_ASIMD },
};

/*
 * What the registers say that are not 0. First with nothing shown: Linux 4.11's safe values of its hidden fields, and no FP or SIMD. The shown
 * fields come in at boot, once all CPUs are up: a CPU that starts later without something that HWCAP announces is not let in
 * (verify_local_cpu_capabilities).
 */
static struct {
	u32 reg;
	u64 val;
} said[] __read_mostly = {
	{ SYS_ID_AA64ISAR0_EL1, 0 },
	{ SYS_ID_AA64PFR0_EL1, (u64)(ID_AA64PFR0_FP_NI & 0xf) << ID_AA64PFR0_FP_SHIFT |
			       (u64)(ID_AA64PFR0_ASIMD_NI & 0xf) << ID_AA64PFR0_ASIMD_SHIFT |
			       ID_AA64PFR0_EL1_64BIT_ONLY << ID_AA64PFR0_EL1_SHIFT |
			       ID_AA64PFR0_EL0_64BIT_ONLY << ID_AA64PFR0_EL0_SHIFT },
	{ SYS_ID_AA64DFR0_EL1, 0x6 << ID_AA64DFR0_DEBUGVER_SHIFT },
	{ SYS_ID_AA64MMFR0_EL1, (u64)ID_AA64MMFR0_TGRAN4_NI << ID_AA64MMFR0_TGRAN4_SHIFT |
				(u64)ID_AA64MMFR0_TGRAN64_NI << ID_AA64MMFR0_TGRAN64_SHIFT },
};

static void __init show_fields(void)
{
	int i, j;

	for (i = 0; i < ARRAY_SIZE(said); i++)
		for (j = 0; j < ARRAY_SIZE(shown); j++) {
			u64 field;

			if (shown[j].reg != said[i].reg || !(elf_hwcap & shown[j].hwcap))
				continue;
			field = min_t(u64, read_system_reg(shown[j].reg) >> shown[j].shift & 0xf, shown[j].max);
			said[i].val = (said[i].val & ~(0xfULL << shown[j].shift)) | field << shown[j].shift;
		}
}

/*
 * The registers of Op0 = 3, Op1 = 0, CRn = 0: CRm = 0 has three, CRm = 4 to 7 are the ID_AA64* ones, where what has no name yet reads as 0.
 * CRm = 1 to 3 describe AArch32 and stay undefined, as in Linux.
 */
static int read_id_reg(u32 id, u64 *val)
{
	u32 crm = (id >> 8) & 0xf;
	int i;

	switch (id) {
	case SYS_MIDR_EL1:
		*val = read_cpuid_id();
		return 0;
	case SYS_MPIDR_EL1:
		*val = SYS_MPIDR_SAFE_VAL;
		return 0;
	case SYS_REVIDR_EL1:
		*val = 0;
		return 0;
	}
	if (crm < 4 || crm > 7)
		return 1;
	*val = 0;
	for (i = 0; i < ARRAY_SIZE(said); i++)
		if (said[i].reg == id)
			*val = said[i].val;
	return 0;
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

	if (read_id_reg(id, &val))
		return 1;

	if (rt != 31)
		regs->regs[rt] = val;
	regs->pc += 4;
	return 0;
}

static struct undef_hook mrs_hook = {
	.instr_mask = 0xfffff000, /* mrs xt, s3_0_c0_cM_N */
	.instr_val = 0xd5380000,
	.pstate_mask = PSR_MODE_MASK,
	.pstate_val = PSR_MODE_EL0t,
	.fn = emulate_mrs,
};

/* before the first program: the initramfs is unpacked at rootfs_initcall */
static int __init cpuid_emul_init(void)
{
	show_fields();
	register_undef_hook(&mrs_hook);
	/* only now: glibc reads MIDR_EL1 in every program that sees this */
	elf_hwcap |= HWCAP_CPUID;
	return 0;
}
core_initcall(cpuid_emul_init);
