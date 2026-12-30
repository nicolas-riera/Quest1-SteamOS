// absent_library.h: a library that a 32-bit game is not told to have, because what one begins with is missing in it (patches/56-absent-library.patch,
// docs/quest-games.md, "A library that has nothing to give").
//
// The engine has AAudio for 64-bit games only. A 32-bit one got the library from dlopen() and nothing from dlsym(): FMOD, which looks for the
// library alone, called what it had not got, and POKER VR ended in its first scene (2026-12-28). On an Android before 8 there is no such library, and
// every sound engine goes on to OpenSL ES then, which 32-bit games have here.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string_view>

namespace encore {
// The function that nothing can be done without in that library, or none: the library is given as it is.
constexpr std::string_view first_function(std::string_view soname) {
  if (soname == "libaaudio.so") return "AAudio_createStreamBuilder";
  return {};
}
// `callable`: whether the library has that function for this game.
template <class Callable>
bool absent_library(std::string_view soname, Callable callable) {
  const auto first = first_function(soname);
  return !first.empty() && !callable(first);
}
}  // namespace encore
