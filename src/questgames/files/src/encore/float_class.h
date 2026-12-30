// The kinds of a number as Android's C library names them (bionic/libc/bionic/fpclassify.cpp, include/math.h), which are not glibc's: what
// fpclassify(), isnormal() and signbit() of a game built against older headers call. docs/quest-games.md, "Functions that no game had asked for yet".
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <bit>
#include <cstdint>

namespace encore {
enum FloatClass : int { kInfinite = 1, kNan = 2, kNormal = 4, kSubnormal = 8, kZero = 16 };

constexpr int float_class(bool exponent_zero, bool exponent_full, bool fraction_zero) {
  if (exponent_full) return fraction_zero ? kInfinite : kNan;
  if (exponent_zero) return fraction_zero ? kZero : kSubnormal;
  return kNormal;
}
constexpr int float_class(float x) {
  const auto bits = std::bit_cast<std::uint32_t>(x);
  const auto exponent = bits >> 23 & 0xff;
  return float_class(!exponent, exponent == 0xff, !(bits & 0x7fffff));
}
constexpr int float_class(double x) {
  const auto bits = std::bit_cast<std::uint64_t>(x);
  const auto exponent = bits >> 52 & 0x7ff;
  return float_class(!exponent, exponent == 0x7ff, !(bits & 0xfffffffffffff));
}
// long double, 128 bits on arm64
constexpr int float_class(std::uint64_t low, std::uint64_t high) {
  const auto exponent = high >> 48 & 0x7fff;
  return float_class(!exponent, exponent == 0x7fff, !(high & 0xffffffffffff) && !low);
}
}  // namespace encore
