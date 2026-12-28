// SPDX-License-Identifier: GPL-3.0-or-later
// A library that Unity meets for the first time on the thread that loads scenes (docs/quest-games.md, "A plugin registered on the wrong thread", 2026-12-28).
//
// Unity registers a native library as a game's code first calls it: it asks the library for UnityPluginLoad, and calls that with the graphics device
// taken over by the calling thread. Only the main and the render thread have one there; on "Loading.Preload" it takes 0 for one, and the game ends.
// Eleven Table Tennis (Unity 2020.3.2f1) comes there with OVRPlugin, from a static constructor in its first scene. OVRPlugin's UnityPluginLoad
// keeps a pointer that it uses for nothing but its own unloading, and asks to be told of the device, with a function that does nothing. So Unity is
// told that there is none, which it takes as well: then it touches no device.
#pragma once

#include <sys/prctl.h>

#include <string_view>

namespace encore {
inline bool registered_without_a_device(std::string_view symbol, std::string_view library, std::string_view asker, std::string_view thread) {
  return symbol == "UnityPluginLoad" && library == "libOVRPlugin.so" && asker == "libunity.so" && thread.starts_with("Loading.");
}

// The name of this thread, as the game gave it.
struct ThreadName {
  char text[17] = {};
  ThreadName() { ::prctl(PR_GET_NAME, text); }
  operator std::string_view() const { return text; }
};
}  // namespace encore
