// A 32-bit game's code on the CPU itself (docs/quest-games.md, "32-bit games"): our kernel runs a thread of this 64-bit process in
// AArch32 until its next system call, fault or signal (kernel/a32_run.c). Without that kernel, the translator (cpu/a32_backend.h).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "cpu/a32_backend.h"

namespace venture {
// Asked once. VENTURE_CPU_ENGINE=dynarmic: no, for comparisons.
bool a32_runs_natively();
CpuBackend& native_a32_backend(A32MemoryQuery query);
}  // namespace venture
