// Calls that Venture answers for 64-bit games and leaves out for 32-bit ones, and that games on this headset make: the first one ends them
// (docs/quest-games.md, "32-bit games"). Each has its description in core/generated already.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cstdint>
#include <span>

#include "hle/libc/abi32.h"
#include "hle/libc/guest_a32.h"
#include "hle/libc/libc_a.h"

namespace venture::hle::libc::guest32 {
namespace {
// bionic's locale.h: ten pointers and fourteen chars, which are unsigned on ARM
void* localeconv() {
  static const auto at = [] {
    struct { std::uint32_t strings[10]; std::uint8_t fields[14]; } wire{};
    std::ranges::fill(wire.strings, h2g32(low_string("")));
    wire.strings[0] = h2g32(low_string("."));
    std::ranges::fill(wire.fields, 255);
    return low_data(std::as_bytes(std::span(&wire, 1)));
  }();
  return g2h(at);
}
void freelocale(void* locale) { deallocate(locale); }
// A set of files is words of 32 bits there, the same bits as in words of 64
bool in_set(std::int32_t fd, std::uint32_t size) {
  if (fd >= 0 && fd < 1024 && static_cast<std::uint32_t>(fd) / 8 < size) return true;
  set_error(err::kEINVAL);
  return false;
}
void fd_set(std::int32_t fd, std::uint32_t* set, std::uint32_t size) {
  if (in_set(fd, size)) set[fd / 32] |= 1u << fd % 32;
}
void fd_clear(std::int32_t fd, std::uint32_t* set, std::uint32_t size) {
  if (in_set(fd, size)) set[fd / 32] &= ~(1u << fd % 32);
}
std::int32_t fd_isset(std::int32_t fd, const std::uint32_t* set, std::uint32_t size) {
  return in_set(fd, size) ? set[fd / 32] >> fd % 32 & 1 : -1;
}
// long double is double there
double strtold_l(const char* text, std::uint32_t* end, std::uint32_t) {
  char* stop = nullptr;
  const double value = parse_double(text, &stop);
  if (end) *end = h2g32(stop);
  return value;
}
}  // namespace

void more_calls() {
  if (process_config().isa() != GuestIsa::a32) return;
  abi32::adapt<&localeconv>("localeconv");
  abi32::adapt<&freelocale>("freelocale");
  abi32::adapt<&fd_set>("__FD_SET_chk");
  abi32::adapt<&fd_clear>("__FD_CLR_chk");
  abi32::adapt<&fd_isset>("__FD_ISSET_chk");
  abi32::adapt<&strtold_l>("strtold_l");
  // Meta's old way to talk to another player: it says no, as for 64-bit games (hle/ovrplatform/hle.cpp, send_failed)
  for (const char* name : {"ovr_Net_SendPacket", "ovr_Net_SendPacketToCurrentRoom"})
    a32::register_adapter("libovrplatformloader.so", name, [](CallContext& c) { c.return_x(0); });
}
}  // namespace venture::hle::libc::guest32
