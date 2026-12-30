// SPDX-License-Identifier: GPL-3.0-or-later
// The copy of a finished picture for SteamVR goes to the GPU before the game's next picture (docs/quest-games.md, "The copy that waited behind the
// next picture", 2026-12-28).
//
// A game that draws in OpenGL draws in a GPU context of its own; Vulkan's copies its picture for SteamVR, 0.7 ms, and kgsl holds that copy back until
// the picture is drawn. The game's next picture waits for nothing: it was on the same of kgsl's rings by then, and its 12 ms went first. SteamVR
// holds the game until the copy is done, so nothing was drawn ahead any more: 48 pictures a second in a heavy song, with 15 % of the GPU unused.
// On the ring above, vrcompositor's, the copy takes the GPU as soon as its picture is there.
//
// Vulkan gives that priority to who has CAP_SYS_NICE only, which a game has no business having; kgsl asks nobody. So it is written into the ioctl
// that makes the context, which the driver's library calls through libhybris (as src/vklayer-steamvr/quest1_ctxring.c does in vrcompositor).
#pragma once

#include <sys/ioctl.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>

#include "common/log.h"

namespace encore::copy_ring {
struct KgslContext {
  std::uint32_t flags, id;
};
inline constexpr unsigned kKgsl = 0x09, kNewContext = 0x13;
inline constexpr std::uint32_t kVrcompositor = 4;  // kgsl's priority, 4 to a ring, 0 the first; 8 is what everybody gets

inline constexpr std::uint32_t with_priority(std::uint32_t flags, std::uint32_t priority) {
  return (flags & ~(0xfu << 12)) | priority << 12;
}

inline std::atomic<bool> above{false};  // the contexts made now are the copies'

inline int driver_ioctl(int fd, int request, void* arg) {
  const auto r = static_cast<unsigned>(request);
  if (!above || !arg || _IOC_TYPE(r) != kKgsl || _IOC_NR(r) != kNewContext) return ::ioctl(fd, static_cast<unsigned long>(r), arg);
  auto* context = static_cast<KgslContext*>(arg);
  const auto asked = context->flags;
  context->flags = with_priority(asked, kVrcompositor);
  int result = ::ioctl(fd, static_cast<unsigned long>(r), arg);
  if (result) {
    context->flags = asked;
    result = ::ioctl(fd, static_cast<unsigned long>(r), arg);
  }
  const int error = errno;
  venture::log::info("gles", "The copies' GPU context: flags {:#x} asked, {:#x} given", asked, context->flags);
  errno = error;
  return result;
}

inline void* symbol(const char* name, const char* library) {
  return name && library && !std::strcmp(name, "ioctl") && std::strstr(library, "libgsl.so") ? reinterpret_cast<void*>(driver_ioctl) : nullptr;
}

// While it lives, the GPU contexts that the driver makes are the copies'.
struct Making {
  Making() { above = true; }
  ~Making() { above = false; }
};
}  // namespace encore::copy_ring
