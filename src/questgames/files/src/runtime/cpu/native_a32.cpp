// The CPU of a 32-bit game's thread, by our kernel's a32_run (native_a32.h). The guest's memory is this process' first 4 GB, so an
// address is the same on both sides; what the game asks of Android comes back as a system call that Venture's own stubs make.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpu/native_a32.h"

#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string_view>

#include "common/log.h"
#include "core/address_space.h"
#include "cpu/native_a32_rules.h"

namespace venture {
namespace {
// kernel/a32_run.h
constexpr long kRun = 0x51314133;
enum Left : long { kSvc = 1, kSignal, kFault, kUndefined };
struct State {
  std::uint32_t r[16], cpsr, tpidrurw, tpidruro, esr;
  std::uint64_t far;
  std::uint32_t halt, pad;
};
static_assert(sizeof(State) == 96 && offsetof(State, far) == 80 && offsetof(State, halt) == 88);
struct alignas(16) Vectors { std::uint64_t d[32]; };

// The vector registers and the floating point controls are the CPU's own in both states: loaded and kept here, around the call.
long enter(State* state, Vectors* vectors, std::uint64_t fpcr, std::uint64_t& fpsr) {
  register long x0 __asm__("x0") = kRun;
  register State* x1 __asm__("x1") = state;
  register long x2 __asm__("x2") = 0, x3 __asm__("x3") = 0, x4 __asm__("x4") = 0, x8 __asm__("x8") = SYS_prctl;
  std::uint64_t host;
  __asm__ volatile(
      "mrs %[host], fpcr\n\t"
      "ldp q0, q1, [%[v]]\n\tldp q2, q3, [%[v], #32]\n\tldp q4, q5, [%[v], #64]\n\tldp q6, q7, [%[v], #96]\n\t"
      "ldp q8, q9, [%[v], #128]\n\tldp q10, q11, [%[v], #160]\n\tldp q12, q13, [%[v], #192]\n\tldp q14, q15, [%[v], #224]\n\t"
      "msr fpcr, %[fpcr]\n\tmsr fpsr, %[fpsr]\n\t"
      "svc #0\n\t"
      "mrs %[fpsr], fpsr\n\tmrs %[fpcr], fpcr\n\tmsr fpcr, %[host]\n\t"
      "stp q0, q1, [%[v]]\n\tstp q2, q3, [%[v], #32]\n\tstp q4, q5, [%[v], #64]\n\tstp q6, q7, [%[v], #96]\n\t"
      "stp q8, q9, [%[v], #128]\n\tstp q10, q11, [%[v], #160]\n\tstp q12, q13, [%[v], #192]\n\tstp q14, q15, [%[v], #224]"
      : "+r"(x0), [host] "=&r"(host), [fpcr] "+r"(fpcr), [fpsr] "+r"(fpsr)
      : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x8), [v] "r"(vectors)
      : "memory", "cc", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15",
        "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31");
  // the game may have written its rounding and flush modes: they come back with the flags
  fpsr = (fpsr & 0xffffffffu) | fpcr << 32;
  return x0;
}

int halt_signal = 0;

class NativeA32Cpu final : public Cpu {
 public:
  explicit NativeA32Cpu(A32MemoryQuery query) : query_(query) { state_.cpsr = 0x10; }

  CpuExit run() override {
    thread_local const pid_t thread = static_cast<pid_t>(syscall(SYS_gettid));
    tid_.store(thread, std::memory_order_relaxed);
    for (;;) {
      in_guest_.store(true, std::memory_order_seq_cst);
      std::uint64_t flags = a32::fpsr_of(fpscr_);
      const auto why = enter(&state_, &vectors_, a32::fpcr_of(fpscr_), flags);
      in_guest_.store(false, std::memory_order_relaxed);
      fpscr_ = a32::fpscr_of(static_cast<std::uint32_t>(flags >> 32), static_cast<std::uint32_t>(flags));
      switch (why) {
        case kSvc: {
          const bool thumb = state_.cpsr & 0x20;
          svc_width_ = thumb ? 2 : 4;
          svc_ = thumb ? *g2h<std::uint16_t>(state_.r[15] - 2) & 0xff : *g2h<std::uint32_t>(state_.r[15] - 4) & 0xffffff;
          if (svc_ != kSvcHleCallFast && svc_ != kSvcHleCallFastFp) return CpuExit::Svc;
          if (!dispatch_hle_in_jit()) return has_hle_exception() ? CpuExit::HleException : CpuExit::Svc;
          break;
        }
        case kSignal:  // a halt, or a signal of this program's own, whose handler has run
          break;
        case kFault:
          fault_ = {state_.far, a32::fault_writes(state_.esr), a32::fault_executes(state_.esr)};
          return CpuExit::MemoryFault;
        case kUndefined: {
          const auto word = instruction();
          if (word && a32::barrier(word, state_.cpsr)) {
            std::atomic_thread_fence(std::memory_order_seq_cst);
            state_.r[15] += 4;
            break;
          }
          return a32::breakpoint(word, state_.cpsr) ? CpuExit::Breakpoint : CpuExit::UndefinedInstruction;
        }
        default:
          throw std::runtime_error("a32_run failed: " + std::to_string(why));
      }
      if (std::atomic_ref<std::uint32_t>(state_.halt).exchange(0, std::memory_order_seq_cst)) return CpuExit::HaltRequested;
    }
  }
  void request_halt() override {
    std::atomic_ref<std::uint32_t>(state_.halt).store(1, std::memory_order_seq_cst);
    if (in_guest_.load(std::memory_order_seq_cst)) syscall(SYS_tgkill, getpid(), tid_.load(std::memory_order_relaxed), halt_signal);
  }

  GuestIsa isa() const override { return GuestIsa::a32; }
  std::uint32_t svc_immediate() const override { return svc_; }
  std::uint32_t trap_instruction_size() const override { return svc_width_; }
  CpuFault fault() const override { return fault_; }
  std::uint64_t x(int i) const override { return state_.r[index(i)]; }
  void set_x(int i, std::uint64_t value) override { state_.r[index(i)] = static_cast<std::uint32_t>(value); }
  std::uint64_t lr() const override { return state_.r[14]; }
  void set_lr(std::uint64_t value) override { state_.r[14] = narrow(value); }
  std::uint64_t hle_call_id() const override { return state_.r[12]; }
  std::uint64_t syscall_number() const override { return state_.r[7]; }
  std::uint64_t frame_pointer() const override { return state_.r[state_.cpsr & 0x20 ? 7 : 11]; }
  std::uint64_t sp() const override { return state_.r[13]; }
  void set_sp(std::uint64_t value) override { state_.r[13] = narrow(value); }
  std::uint64_t pc() const override { return state_.r[15]; }
  void set_pc(std::uint64_t value) override {
    const auto p = narrow(value);
    state_.cpsr = (state_.cpsr & ~0x20u) | (p & 1) << 5;
    state_.r[15] = p & (p & 1 ? ~1u : ~3u);
  }
  std::uint32_t pstate() const override { return state_.cpsr | 0x10; }
  void set_pstate(std::uint32_t value) override {
    if (value & 0x200) throw std::invalid_argument("A32 big-endian state is unsupported");
    state_.cpsr = value;
  }
  std::uint32_t fpcr() const override { return fpscr_; }
  void set_fpcr(std::uint32_t value) override { fpscr_ = value; }
  std::uint32_t fpsr() const override { return fpscr_; }
  void set_fpsr(std::uint32_t value) override { fpscr_ = value; }
  Vec128 v(int i) const override { return {vectors_.d[index(i, 32)], 0}; }
  void set_v(int i, Vec128 value) override { vectors_.d[index(i, 32)] = value.lo; }
  std::uint64_t tpidr() const override { return state_.tpidrurw; }
  void set_tpidr(std::uint64_t value) override { state_.tpidrurw = narrow(value); }
  std::uint64_t tpidrro() const override { return state_.tpidruro; }
  void set_tpidrro(std::uint64_t value) override { state_.tpidruro = narrow(value); }
  void clear_exclusive() override {}  // each way into the game's code clears it
  CpuProfileSnapshot profile_snapshot(std::uintptr_t ip) const noexcept override { return {state_.r[15], ip < 1ull << 32}; }

 private:
  static std::uint32_t narrow(std::uint64_t value) {
    if (value > UINT32_MAX) throw std::overflow_error("A32 address exceeds 4 GiB");
    return static_cast<std::uint32_t>(value);
  }
  static int index(int i, int count = 16) {
    if (i < 0 || i >= count) throw std::out_of_range("A32 register");
    return i;
  }
  // The instruction at the pc, a thumb one's halves in their order; 0: there is none to read
  std::uint32_t instruction() const {
    const auto p = state_.r[15];
    if (!query_(p, 2, kProtRead)) return 0;
    if (!(state_.cpsr & 0x20)) return query_(p, 4, kProtRead) ? *g2h<std::uint32_t>(p) : 0;
    const std::uint32_t first = *g2h<std::uint16_t>(p);
    if (first < 0xe800) return first;
    return query_(p + 2, 2, kProtRead) ? first << 16 | *g2h<std::uint16_t>(p + 2) : 0;
  }

  A32MemoryQuery query_;
  State state_{};
  Vectors vectors_{};
  std::uint32_t fpscr_ = 0, svc_ = 0, svc_width_ = 4;
  CpuFault fault_{};
  std::atomic<bool> in_guest_{false};
  std::atomic<pid_t> tid_{0};
};

class NativeA32Backend final : public CpuBackend {
 public:
  explicit NativeA32Backend(A32MemoryQuery query) : query_(query) {
    // a signal that nobody has, from the low end: what makes a thread leave the game's code
    for (int signal = SIGRTMIN; signal <= SIGRTMAX && !halt_signal; ++signal) {
      struct sigaction now {};
      if (sigaction(signal, nullptr, &now) || now.sa_handler != SIG_DFL) continue;
      now.sa_handler = [](int) {};
      now.sa_flags = SA_RESTART | SA_ONSTACK;
      if (!sigaction(signal, &now, nullptr)) halt_signal = signal;
    }
    if (!halt_signal) throw std::runtime_error("native-a32: no free signal");
    log::info("cpu", "native-a32: the game's 32-bit code runs on the CPU, halt signal {}", halt_signal);
  }
  const CpuBackendInfo& info() const override { return info_; }
  std::unique_ptr<Cpu> create_cpu() override { return std::make_unique<NativeA32Cpu>(query_); }
  void invalidate(GuestAddr p, std::uint64_t n, InvalidationCause cause) override {
    if (cause == InvalidationCause::unmap || cause == InvalidationCause::advise || !n || p >= 1ull << 32) return;
    n = std::min<std::uint64_t>(n, (1ull << 32) - p);
    if (query_(p, n, kProtRead)) __builtin___clear_cache(g2h<char>(p), g2h<char>(p) + n);
  }

 private:
  // Linux arm64's COMPAT_HWCAP, as the translator says it (cpu/dynarmic_a32_backend.cpp)
  const CpuBackendInfo info_{"native-a32", 0x001fb0d6, 0};
  A32MemoryQuery query_;
};
}  // namespace

bool a32_runs_natively() {
  static const bool yes = [] {
    if (const char* forced = std::getenv("VENTURE_CPU_ENGINE"); forced && std::string_view(forced) == "dynarmic") return false;
    // our kernel reads the state first; another one does not know the call
    return syscall(SYS_prctl, kRun, 8, 0, 0, 0) == -1 && errno == EFAULT;
  }();
  return yes;
}
CpuBackend& native_a32_backend(A32MemoryQuery query) {
  static auto* backend = new NativeA32Backend(query);
  return *backend;
}
}  // namespace venture
